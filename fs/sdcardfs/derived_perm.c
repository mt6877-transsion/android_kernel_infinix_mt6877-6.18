/*
 * fs/sdcardfs/derived_perm.c
 *
 * Copyright (c) 2013 Samsung Electronics Co. Ltd
 *   Authors: Daeho Jeong, Woojoong Lee, Seunghwan Hyun,
 *               Sunghwan Yun, Sungjong Seo
 *
 * This program has been developed as a stackable file system based on
 * the WrapFS which written by
 *
 * Copyright (c) 1998-2011 Erez Zadok
 * Copyright (c) 2009     Shrikar Archak
 * Copyright (c) 2003-2011 Stony Brook University
 * Copyright (c) 2003-2011 The Research Foundation of SUNY
 *
 * This file is dual licensed.  It may be redistributed and/or modified
 * under the terms of the Apache 2.0 License OR version 2 of the GNU
 * General Public License.
 */

#include "sdcardfs.h"

void setup_derived_state(struct inode *inode, perm_t perm, userid_t userid,
			 uid_t uid)
{
	struct sdcardfs_inode_data *data = SDCARDFS_I(inode)->data;

	data->perm = perm;
	data->userid = userid;
	data->d_uid = uid;
	data->under_android = false;
	data->under_cache = false;
	data->under_obb = false;
}

/*
 * By default, each inode inherits from its parent. Derive the state of the
 * inode from the one of the directory it is in and from its name.
 */
void get_derived_permission(struct inode *dir, struct inode *inode,
			    const struct qstr *name)
{
	static const struct qstr q_Android = QSTR_LITERAL("Android");
	static const struct qstr q_data = QSTR_LITERAL("data");
	static const struct qstr q_sandbox = QSTR_LITERAL("sandbox");
	static const struct qstr q_obb = QSTR_LITERAL("obb");
	static const struct qstr q_media = QSTR_LITERAL("media");
	static const struct qstr q_cache = QSTR_LITERAL("cache");
	struct sdcardfs_inode_info *info = SDCARDFS_I(inode);
	struct sdcardfs_inode_info *parent_info = SDCARDFS_I(dir);
	struct sdcardfs_inode_data *parent = parent_info->data;
	struct sdcardfs_inode_data *data = info->data;
	struct sdcardfs_inode_data new = {
		.perm = PERM_INHERIT,
		.userid = parent->userid,
		.d_uid = parent->d_uid,
		.under_android = parent->under_android,
		.under_cache = parent->under_cache,
		.under_obb = parent->under_obb,
	};
	bool own_top = false;
	unsigned long user_num;
	appid_t appid;

	/* Files don't get special labels */
	if (!S_ISDIR(inode->i_mode))
		goto out;

	switch (parent->perm) {
	case PERM_INHERIT:
	case PERM_ANDROID_PACKAGE_CACHE:
		break;
	case PERM_PRE_ROOT:
		/* Legacy internal layout places users at top level */
		new.perm = PERM_ROOT;
		if (kstrtoul(name->name, 10, &user_num))
			new.userid = 0;
		else
			new.userid = user_num;
		own_top = true;
		break;
	case PERM_ROOT:
		if (qstr_case_eq(name, &q_Android)) {
			/* App-specific directories inside; let anyone traverse */
			new.perm = PERM_ANDROID;
			new.under_android = true;
			own_top = true;
		}
		break;
	case PERM_ANDROID:
		if (qstr_case_eq(name, &q_data) ||
		    qstr_case_eq(name, &q_sandbox)) {
			new.perm = PERM_ANDROID_DATA;
			own_top = true;
		} else if (qstr_case_eq(name, &q_obb)) {
			new.perm = PERM_ANDROID_OBB;
			new.under_obb = true;
			own_top = true;
		} else if (qstr_case_eq(name, &q_media)) {
			new.perm = PERM_ANDROID_MEDIA;
			own_top = true;
		}
		break;
	case PERM_ANDROID_OBB:
	case PERM_ANDROID_DATA:
	case PERM_ANDROID_MEDIA:
		new.perm = PERM_ANDROID_PACKAGE;
		appid = get_appid(name->name);
		if (appid && !is_excluded(name->name, parent->userid))
			new.d_uid = multiuser_get_uid(parent->userid, appid);
		own_top = true;
		break;
	case PERM_ANDROID_PACKAGE:
		if (qstr_case_eq(name, &q_cache)) {
			new.perm = PERM_ANDROID_PACKAGE_CACHE;
			new.under_cache = true;
		}
		break;
	}
out:
	/* Others may be reading, do not show them anything in between */
	WRITE_ONCE(data->userid, new.userid);
	WRITE_ONCE(data->d_uid, new.d_uid);
	WRITE_ONCE(data->under_android, new.under_android);
	WRITE_ONCE(data->under_cache, new.under_cache);
	WRITE_ONCE(data->under_obb, new.under_obb);
	WRITE_ONCE(data->perm, new.perm);
	set_top(info, own_top ? data_get(data) : top_data_get(parent_info));
}

/*
 * Let generic_permission() decide with an owner, a group and a mode that are
 * derived from the position.
 *
 * Packages own their directories. As without sdcardfs, components with access
 * to the directories of all packages are in ext_data_rw or ext_obb_rw.
 */
void update_derived_attrs(struct inode *inode)
{
	struct sdcardfs_mount_options *opts = &SDCARDFS_SB(inode->i_sb)->options;
	struct sdcardfs_inode_info *info = SDCARDFS_I(inode);
	struct sdcardfs_inode_data *top = top_data_get(info);
	umode_t mode = 0775 & ~opts->mask;
	umode_t owner_mode;
	gid_t gid;

	if (top->under_obb)
		gid = AID_EXT_OBB_RW;
	else if (top->under_android)
		gid = AID_EXT_DATA_RW;
	else if (opts->gid == AID_SDCARD_RW && !opts->default_normal)
		/*
		 * Certain trusted system components only run as owner but
		 * operate across all users.
		 */
		gid = AID_SDCARD_RW;
	else
		gid = multiuser_get_uid(top->userid, opts->gid);

	if (top->perm == PERM_PRE_ROOT)
		/* Secondary users have to traverse the top */
		mode = 0711;
	else if (top->under_android)
		/* Leave +x for others, packages have to reach their files */
		mode &= ~0006;

	/* Do not grant what the lower file system does not allow */
	owner_mode = READ_ONCE(info->lower_inode->i_mode) & 0700;
	mode &= owner_mode | (owner_mode >> 3) | (owner_mode >> 6);

	inode->i_uid = make_kuid(&init_user_ns, top->d_uid);
	inode->i_gid = make_kgid(&init_user_ns, gid);
	WRITE_ONCE(inode->i_mode, (inode->i_mode & S_IFMT) | mode);

	data_put(top);
}

static gid_t get_type(const char *name)
{
	const char *ext = strrchr(name, '.');

	return (ext && get_ext_gid(ext + 1)) ?: AID_MEDIA_RW;
}

/*
 * The group of a lower file tells the quota code what kind of file it is, and
 * its owner has to be the one that sdcardfs uses for its accesses. Directories
 * and files that were created without sdcardfs belong to the package instead.
 *
 * If mode is set, set it as well, the umask of the caller does not matter.
 * have_write tells that the caller has write access to the lower mount.
 */
void fixup_lower_attrs(struct super_block *sb, struct inode *inode,
		       struct dentry *lower, const char *name, umode_t mode,
		       bool have_write)
{
	struct sdcardfs_sb_info *sbi = SDCARDFS_SB(sb);
	struct sdcardfs_inode_info *info = SDCARDFS_I(inode);
	struct sdcardfs_inode_data *data = info->data;
	struct inode *lower_inode = d_inode(lower);
	uid_t uid = sbi->options.fs_low_uid;
	gid_t gid = sbi->options.fs_low_gid;
	struct sdcardfs_inode_data *top;
	struct iattr attrs = {};
	perm_t perm;
	int err;

	if (mode && (lower_inode->i_mode & 0777) != (mode & 0777)) {
		attrs.ia_mode = (lower_inode->i_mode & ~0777) | (mode & 0777);
		attrs.ia_valid |= ATTR_MODE;
	}

	if (!sbi->options.gid_derivation)
		goto apply;

	top = top_data_get(info);
	perm = top->perm;
	data_put(top);
	if (data->under_cache)
		perm = PERM_ANDROID_PACKAGE_CACHE;

	if (data->under_obb) {
		uid = AID_MEDIA_OBB;
		gid = AID_MEDIA_OBB;
	} else if (perm != PERM_PRE_ROOT) {
		uid = multiuser_get_uid(data->userid, uid);
		if (perm == PERM_ANDROID_PACKAGE && uid_is_app(data->d_uid))
			gid = multiuser_get_ext_gid(data->d_uid);
		else if (perm == PERM_ANDROID_PACKAGE_CACHE &&
			 uid_is_app(data->d_uid))
			gid = multiuser_get_ext_cache_gid(data->d_uid);
		else if (perm == PERM_ANDROID_PACKAGE ||
			 perm == PERM_ANDROID_PACKAGE_CACHE ||
			 S_ISDIR(inode->i_mode))
			gid = multiuser_get_uid(data->userid, AID_MEDIA_RW);
		else
			gid = multiuser_get_uid(data->userid, get_type(name));
	}

	if (i_uid_read(lower_inode) != uid || i_gid_read(lower_inode) != gid) {
		attrs.ia_uid = make_kuid(&init_user_ns, uid);
		attrs.ia_gid = make_kgid(&init_user_ns, gid);
		attrs.ia_valid |= ATTR_UID | ATTR_GID;
	}
apply:
	if (!attrs.ia_valid)
		return;

	attrs.ia_valid |= ATTR_FORCE;
	err = have_write ? 0 : mnt_want_write(sbi->lower_mnt);
	if (!err) {
		inode_lock(lower_inode);
		err = notify_change(mnt_idmap(sbi->lower_mnt), lower, &attrs,
				    NULL);
		inode_unlock(lower_inode);
		if (!have_write)
			mnt_drop_write(sbi->lower_mnt);
	}
	if (err)
		pr_debug("failed to change the owner of %pd: %d\n", lower, err);
}

static bool descendant_may_need_fixup(struct sdcardfs_inode_data *data,
				      struct limit_search *limit)
{
	if (data->perm == PERM_ROOT)
		return !(limit->flags & BY_USERID) ||
		       data->userid == limit->userid;
	return data->perm == PERM_PRE_ROOT || data->perm == PERM_ANDROID;
}

static bool needs_fixup(perm_t perm)
{
	return perm == PERM_ANDROID_DATA || perm == PERM_ANDROID_OBB ||
	       perm == PERM_ANDROID_MEDIA;
}

/*
 * All paths end at /Android/data, /Android/obb and /Android/media, which is
 * at a depth of at most 3.
 */
static void __fixup_perms_recursive(struct dentry *dentry,
				    struct limit_search *limit, int depth)
{
	struct sdcardfs_inode_data *data;
	struct dentry *child;
	struct inode *inode;

	spin_lock_nested(&dentry->d_lock, depth);
	inode = d_inode(dentry);
	if (!inode)
		goto out;

	data = SDCARDFS_I(inode)->data;
	if (needs_fixup(data->perm)) {
		hlist_for_each_entry(child, &dentry->d_children, d_sib) {
			spin_lock_nested(&child->d_lock, depth + 1);
			if (d_inode(child) &&
			    (!(limit->flags & BY_NAME) ||
			     qstr_case_eq(&child->d_name, &limit->name)))
				get_derived_permission(inode, d_inode(child),
						       &child->d_name);
			spin_unlock(&child->d_lock);
		}
	} else if (descendant_may_need_fixup(data, limit)) {
		hlist_for_each_entry(child, &dentry->d_children, d_sib)
			__fixup_perms_recursive(child, limit, depth + 1);
	}
out:
	spin_unlock(&dentry->d_lock);
}

void fixup_perms_recursive(struct dentry *dentry, struct limit_search *limit)
{
	__fixup_perms_recursive(dentry, limit, 0);
}
