/*
 * fs/sdcardfs/inode.c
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

/*
 * The lower files belong to the media server, all accesses to them run with
 * its user and group.
 */
const struct cred *override_fsids(struct inode *inode)
{
	struct sdcardfs_mount_options *opts = &SDCARDFS_SB(inode->i_sb)->options;
	struct sdcardfs_inode_data *data = SDCARDFS_I(inode)->data;
	uid_t uid = opts->fs_low_uid;
	struct cred *cred;

	cred = prepare_creds();
	if (!cred)
		return NULL;

	if (opts->gid_derivation) {
		if (data->under_obb)
			uid = AID_MEDIA_OBB;
		else
			uid = multiuser_get_uid(data->userid, uid);
	}
	cred->fsuid = make_kuid(&init_user_ns, uid);
	cred->fsgid = make_kgid(&init_user_ns, opts->fs_low_gid);

	return override_creds(cred);
}

void revert_fsids(const struct cred *old_cred)
{
	put_cred(revert_creds(old_cred));
}

/* Owner, group and mode are derived, the rest comes from the lower inode */
void sdcardfs_copy_attrs(struct inode *inode)
{
	struct inode *lower_inode = sdcardfs_lower_inode(inode);

	fsstack_copy_attr_times(inode, lower_inode);
	inode->i_blkbits = lower_inode->i_blkbits;
	set_nlink(inode, lower_inode->i_nlink);
	update_derived_attrs(inode);
}

static struct dentry *sdcardfs_lock_lower(struct dentry *dir)
{
	struct dentry *lower_dir = sdcardfs_get_lower(dir);

	inode_lock_nested(d_inode(lower_dir), I_MUTEX_PARENT);
	return lower_dir;
}

static void sdcardfs_unlock_lower(struct dentry *lower_dir)
{
	inode_unlock(d_inode(lower_dir));
	dput(lower_dir);
}

static void sdcardfs_update_dir(struct inode *dir)
{
	sdcardfs_copy_attrs(dir);
	fsstack_copy_inode_size(dir, sdcardfs_lower_inode(dir));
}

/* Tell media scanners to stay out of a directory, which is locked */
static void sdcardfs_create_nomedia(struct mnt_idmap *idmap,
				    struct dentry *lower)
{
	struct inode *lower_inode = d_inode(lower);
	struct dentry *nomedia;
	int err = 0;

	inode_lock_nested(lower_inode, I_MUTEX_CHILD);
	nomedia = lookup_noperm(&QSTR(".nomedia"), lower);
	if (IS_ERR(nomedia)) {
		err = PTR_ERR(nomedia);
	} else {
		if (d_is_negative(nomedia))
			err = vfs_create(idmap, lower_inode, nomedia,
					 S_IFREG | 0664, true);
		dput(nomedia);
	}
	inode_unlock(lower_inode);
	if (err)
		pr_err("failed to create .nomedia in %pd: %d\n", lower, err);
}

static int sdcardfs_create_object(struct inode *dir, struct dentry *dentry,
				  umode_t mode)
{
	struct qstr name = QSTR_LEN(dentry->d_name.name, dentry->d_name.len);
	struct super_block *sb = dir->i_sb;
	struct vfsmount *lower_mnt = SDCARDFS_SB(sb)->lower_mnt;
	struct mnt_idmap *idmap = mnt_idmap(lower_mnt);
	struct dentry *lower_dir, *lower;
	const struct cred *old_cred;
	struct inode *inode;
	perm_t perm;
	int err;

	if (!check_caller_access_to_name(dir, &dentry->d_name))
		return -EACCES;

	if (S_ISDIR(mode) && !check_min_free_space(sb, sb->s_blocksize))
		return -ENOSPC;

	old_cred = override_fsids(dir);
	if (!old_cred)
		return -ENOMEM;

	err = mnt_want_write(lower_mnt);
	if (err)
		goto out_revert;

	/* The lower dentry of the lookup may be stale, get it again */
	lower_dir = sdcardfs_lock_lower(dentry->d_parent);
	lower = lookup_noperm(&name, lower_dir);
	if (IS_ERR(lower)) {
		err = PTR_ERR(lower);
		goto out_unlock;
	}
	if (d_is_positive(lower)) {
		err = -EEXIST;
		goto out_dput;
	}

	if (S_ISDIR(mode)) {
		lower = vfs_mkdir(idmap, d_inode(lower_dir), lower, mode);
		if (IS_ERR(lower)) {
			err = PTR_ERR(lower);
			goto out_unlock;
		}
		if (d_unhashed(lower) || d_is_negative(lower))
			err = -EIO;
	} else {
		err = vfs_create(idmap, d_inode(lower_dir), lower, mode, true);
	}
	if (err)
		goto out_dput;

	inode = sdcardfs_iget(sb, d_inode(lower));
	if (IS_ERR(inode)) {
		err = PTR_ERR(inode);
		goto out_dput;
	}

	get_derived_permission(dir, inode, &dentry->d_name);
	perm = SDCARDFS_I(inode)->data->perm;
	if (perm == PERM_ANDROID_DATA || perm == PERM_ANDROID_OBB)
		sdcardfs_create_nomedia(idmap, lower);
	fixup_lower_attrs(sb, inode, lower, dentry->d_name.name, mode, true);
	sdcardfs_copy_attrs(inode);

	sdcardfs_set_lower(dentry, dget(lower));
	d_instantiate(dentry, inode);
	sdcardfs_update_dir(dir);
out_dput:
	dput(lower);
out_unlock:
	sdcardfs_unlock_lower(lower_dir);
	mnt_drop_write(lower_mnt);
out_revert:
	revert_fsids(old_cred);
	return err;
}

static int sdcardfs_create(struct mnt_idmap *idmap, struct inode *dir,
			   struct dentry *dentry, umode_t mode, bool want_excl)
{
	return sdcardfs_create_object(dir, dentry, S_IFREG | 0664);
}

static struct dentry *sdcardfs_mkdir(struct mnt_idmap *idmap,
				     struct inode *dir, struct dentry *dentry,
				     umode_t mode)
{
	return ERR_PTR(sdcardfs_create_object(dir, dentry, S_IFDIR | 0775));
}

static int sdcardfs_remove_object(struct inode *dir, struct dentry *dentry,
				  bool is_dir)
{
	struct vfsmount *lower_mnt = SDCARDFS_SB(dir->i_sb)->lower_mnt;
	struct mnt_idmap *idmap = mnt_idmap(lower_mnt);
	struct dentry *lower_dir, *lower;
	const struct cred *old_cred;
	int err;

	if (!check_caller_access_to_name(dir, &dentry->d_name))
		return -EACCES;

	old_cred = override_fsids(dir);
	if (!old_cred)
		return -ENOMEM;

	err = mnt_want_write(lower_mnt);
	if (err)
		goto out_revert;

	lower_dir = sdcardfs_lock_lower(dentry->d_parent);
	lower = sdcardfs_get_lower(dentry);
	if (lower->d_parent != lower_dir || d_unhashed(lower))
		err = -ESTALE;
	else if (is_dir)
		err = vfs_rmdir(idmap, d_inode(lower_dir), lower);
	else
		err = vfs_unlink(idmap, d_inode(lower_dir), lower, NULL);

	if (!err) {
		if (is_dir)
			clear_nlink(d_inode(dentry));
		else
			set_nlink(d_inode(dentry), d_inode(lower) ?
				  d_inode(lower)->i_nlink : 0);
		sdcardfs_update_dir(dir);
		/* The name may come back below this mount */
		d_drop(dentry);
	}
	dput(lower);
	sdcardfs_unlock_lower(lower_dir);
	mnt_drop_write(lower_mnt);
out_revert:
	revert_fsids(old_cred);
	return err;
}

static int sdcardfs_unlink(struct inode *dir, struct dentry *dentry)
{
	return sdcardfs_remove_object(dir, dentry, false);
}

static int sdcardfs_rmdir(struct inode *dir, struct dentry *dentry)
{
	return sdcardfs_remove_object(dir, dentry, true);
}

static int sdcardfs_rename(struct mnt_idmap *idmap, struct inode *old_dir,
			   struct dentry *old_dentry, struct inode *new_dir,
			   struct dentry *new_dentry, unsigned int flags)
{
	struct qstr name = QSTR_LEN(new_dentry->d_name.name,
				    new_dentry->d_name.len);
	struct super_block *sb = old_dir->i_sb;
	struct vfsmount *lower_mnt = SDCARDFS_SB(sb)->lower_mnt;
	struct inode *inode = d_inode(old_dentry);
	struct dentry *lower_old_dir, *lower_new_dir;
	struct dentry *lower_old, *lower_new, *trap;
	const struct cred *old_cred;
	struct renamedata rd = {};
	int err;

	/* The VFS has already checked for RENAME_NOREPLACE */
	if (flags & ~RENAME_NOREPLACE)
		return -EINVAL;

	if (!check_caller_access_to_name(old_dir, &old_dentry->d_name) ||
	    !check_caller_access_to_name(new_dir, &new_dentry->d_name))
		return -EACCES;

	old_cred = override_fsids(new_dir);
	if (!old_cred)
		return -ENOMEM;

	err = mnt_want_write(lower_mnt);
	if (err)
		goto out_revert;

	lower_old_dir = sdcardfs_get_lower(old_dentry->d_parent);
	lower_new_dir = sdcardfs_get_lower(new_dentry->d_parent);
	lower_old = sdcardfs_get_lower(old_dentry);

	trap = lock_rename(lower_old_dir, lower_new_dir);
	if (IS_ERR(trap)) {
		err = PTR_ERR(trap);
		goto out_put;
	}

	/* Replace the target under the name that it has on disk */
	if (d_really_is_positive(new_dentry))
		lower_new = sdcardfs_get_lower(new_dentry);
	else
		lower_new = lookup_noperm(&name, lower_new_dir);
	if (IS_ERR(lower_new)) {
		err = PTR_ERR(lower_new);
		goto out_unlock;
	}

	err = -ESTALE;
	if (lower_old->d_parent != lower_old_dir || d_unhashed(lower_old) ||
	    lower_new->d_parent != lower_new_dir)
		goto out_dput;
	if (d_really_is_positive(new_dentry) && d_unhashed(lower_new))
		goto out_dput;
	err = -EINVAL;
	if (trap == lower_old)
		goto out_dput;
	err = -ENOTEMPTY;
	if (trap == lower_new)
		goto out_dput;
	err = -EEXIST;
	if ((flags & RENAME_NOREPLACE) && d_is_positive(lower_new))
		goto out_dput;

	rd.mnt_idmap = mnt_idmap(lower_mnt);
	rd.old_parent = lower_old_dir;
	rd.old_dentry = lower_old;
	rd.new_parent = lower_new_dir;
	rd.new_dentry = lower_new;
	err = vfs_rename(&rd);
	if (err)
		goto out_dput;

	sdcardfs_update_dir(new_dir);
	if (new_dir != old_dir)
		sdcardfs_update_dir(old_dir);

	get_derived_permission(new_dir, inode, &new_dentry->d_name);
	fixup_lower_attrs(sb, inode, lower_old, new_dentry->d_name.name, 0,
			  true);
	sdcardfs_copy_attrs(inode);
out_dput:
	dput(lower_new);
out_unlock:
	unlock_rename(lower_old_dir, lower_new_dir);
	/* The owner of everything below may have changed, look it up again */
	if (!err && S_ISDIR(inode->i_mode))
		shrink_dcache_parent(old_dentry);
out_put:
	dput(lower_old);
	dput(lower_new_dir);
	dput(lower_old_dir);
	mnt_drop_write(lower_mnt);
out_revert:
	revert_fsids(old_cred);
	return err;
}

static int sdcardfs_permission(struct mnt_idmap *idmap, struct inode *inode,
			       int mask)
{
	/* The inode may be on its way out during an RCU walk */
	if (mask & MAY_NOT_BLOCK)
		return -ECHILD;

	/* The owner of a package can change at any time */
	update_derived_attrs(inode);

	return generic_permission(&nop_mnt_idmap, inode, mask);
}

static int sdcardfs_setattr(struct mnt_idmap *idmap, struct dentry *dentry,
			    struct iattr *ia)
{
	struct inode *inode = d_inode(dentry);
	struct vfsmount *lower_mnt = SDCARDFS_SB(inode->i_sb)->lower_mnt;
	const struct cred *old_cred;
	struct iattr lower_ia;
	struct dentry *lower;
	int err;

	/*
	 * Allow touch to update the timestamps, the VFS has checked for write
	 * access. Changes to mode, owner and group are ignored.
	 */
	ia->ia_valid |= ATTR_FORCE;
	err = setattr_prepare(&nop_mnt_idmap, dentry, ia);
	if (err)
		return err;

	lower_ia = *ia;
	lower_ia.ia_valid &= ~(ATTR_UID | ATTR_GID | ATTR_MODE | ATTR_FILE |
			       ATTR_OPEN | ATTR_KILL_SUID | ATTR_KILL_SGID |
			       ATTR_KILL_PRIV);
	if (!(lower_ia.ia_valid & ~(ATTR_FORCE | ATTR_CTIME)))
		return 0;

	old_cred = override_fsids(inode);
	if (!old_cred)
		return -ENOMEM;

	err = mnt_want_write(lower_mnt);
	if (err)
		goto out_revert;

	lower = sdcardfs_get_lower(dentry);
	inode_lock(d_inode(lower));
	err = notify_change(mnt_idmap(lower_mnt), lower, &lower_ia, NULL);
	inode_unlock(d_inode(lower));
	dput(lower);
	mnt_drop_write(lower_mnt);

	if (!err) {
		if (ia->ia_valid & ATTR_SIZE)
			truncate_setsize(inode, ia->ia_size);
		sdcardfs_copy_attrs(inode);
	}
out_revert:
	revert_fsids(old_cred);
	return err;
}

static int sdcardfs_getattr(struct mnt_idmap *idmap, const struct path *path,
			    struct kstat *stat, u32 request_mask,
			    unsigned int flags)
{
	struct inode *inode = d_inode(path->dentry);
	const struct cred *old_cred;
	struct path lower_path;
	int err;

	old_cred = override_fsids(inode);
	if (!old_cred)
		return -ENOMEM;

	lower_path.mnt = SDCARDFS_SB(inode->i_sb)->lower_mnt;
	lower_path.dentry = sdcardfs_get_lower(path->dentry);
	err = vfs_getattr(&lower_path, stat, request_mask, flags);
	dput(lower_path.dentry);
	revert_fsids(old_cred);
	if (err)
		return err;

	sdcardfs_copy_attrs(inode);
	fsstack_copy_inode_size(inode, sdcardfs_lower_inode(inode));

	stat->dev = inode->i_sb->s_dev;
	stat->mode = inode->i_mode;
	stat->uid = inode->i_uid;
	stat->gid = inode->i_gid;
	return 0;
}

const struct inode_operations sdcardfs_dir_iops = {
	.create		= sdcardfs_create,
	.lookup		= sdcardfs_lookup,
	.permission	= sdcardfs_permission,
	.unlink		= sdcardfs_unlink,
	.mkdir		= sdcardfs_mkdir,
	.rmdir		= sdcardfs_rmdir,
	.rename		= sdcardfs_rename,
	.setattr	= sdcardfs_setattr,
	.getattr	= sdcardfs_getattr,
};

const struct inode_operations sdcardfs_main_iops = {
	.permission	= sdcardfs_permission,
	.setattr	= sdcardfs_setattr,
	.getattr	= sdcardfs_getattr,
};
