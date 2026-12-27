/*
 * fs/sdcardfs/lookup.c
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

static struct kmem_cache *sdcardfs_dentry_cachep;

int sdcardfs_init_dentry_cache(void)
{
	sdcardfs_dentry_cachep = KMEM_CACHE(sdcardfs_dentry_info,
					    SLAB_RECLAIM_ACCOUNT);

	return sdcardfs_dentry_cachep ? 0 : -ENOMEM;
}

void sdcardfs_destroy_dentry_cache(void)
{
	kmem_cache_destroy(sdcardfs_dentry_cachep);
}

void free_dentry_private_data(struct dentry *dentry)
{
	struct sdcardfs_dentry_info *info = SDCARDFS_D(dentry);

	dput(info->lower);
	dentry->d_fsdata = NULL;
	kmem_cache_free(sdcardfs_dentry_cachep, info);
}

/* Takes over the reference to lower on success */
int new_dentry_private_data(struct dentry *dentry, struct dentry *lower)
{
	struct sdcardfs_dentry_info *info;

	info = kmem_cache_zalloc(sdcardfs_dentry_cachep, GFP_KERNEL);
	if (!info)
		return -ENOMEM;

	spin_lock_init(&info->lock);
	info->lower = lower;
	dentry->d_fsdata = info;

	return 0;
}

static int sdcardfs_inode_test(struct inode *inode, void *lower_inode)
{
	return sdcardfs_lower_inode(inode) == lower_inode;
}

static int sdcardfs_inode_set(struct inode *inode, void *lower_inode)
{
	SDCARDFS_I(inode)->lower_inode = lower_inode;
	return 0;
}

struct inode *sdcardfs_iget(struct super_block *sb, struct inode *lower_inode)
{
	struct inode *inode;

	if (!S_ISREG(lower_inode->i_mode) && !S_ISDIR(lower_inode->i_mode))
		return ERR_PTR(-EACCES);

	if (!igrab(lower_inode))
		return ERR_PTR(-ESTALE);

	inode = iget5_locked(sb, (unsigned long)lower_inode,
			     sdcardfs_inode_test, sdcardfs_inode_set,
			     lower_inode);
	if (!inode) {
		iput(lower_inode);
		return ERR_PTR(-ENOMEM);
	}

	if (!(inode->i_state & I_NEW)) {
		iput(lower_inode);
		return inode;
	}

	inode->i_ino = lower_inode->i_ino;
	inode->i_mode = lower_inode->i_mode & S_IFMT;
	if (S_ISDIR(lower_inode->i_mode)) {
		inode->i_op = &sdcardfs_dir_iops;
		inode->i_fop = &sdcardfs_dir_fops;
	} else {
		inode->i_op = &sdcardfs_main_iops;
		inode->i_fop = &sdcardfs_main_fops;
	}
	inode->i_mapping->a_ops = &sdcardfs_aops;
	fsstack_copy_inode_size(inode, lower_inode);

	unlock_new_inode(inode);
	return inode;
}

struct sdcardfs_name_data {
	struct dir_context ctx;
	const struct qstr *to_find;
	char *name;
	bool found;
};

static bool sdcardfs_name_match(struct dir_context *ctx, const char *name,
				int namelen, loff_t offset, u64 ino,
				unsigned int d_type)
{
	struct sdcardfs_name_data *buf =
		container_of(ctx, struct sdcardfs_name_data, ctx);
	struct qstr candidate = QSTR_INIT(name, namelen);

	if (!qstr_case_eq(buf->to_find, &candidate))
		return true;

	memcpy(buf->name, name, namelen);
	buf->name[namelen] = 0;
	buf->found = true;
	return false;
}

/* Look for a name that only differs in case */
static struct dentry *sdcardfs_lookup_ci(struct super_block *sb,
					 struct dentry *lower_dir,
					 const struct qstr *name)
{
	struct path path = {
		.mnt = SDCARDFS_SB(sb)->lower_mnt,
		.dentry = lower_dir,
	};
	struct sdcardfs_name_data buf = {
		.ctx.actor = sdcardfs_name_match,
		.ctx.count = INT_MAX,
		.to_find = name,
	};
	struct dentry *lower = NULL;
	struct file *file;
	int err;

	buf.name = kmalloc(NAME_MAX + 1, GFP_KERNEL);
	if (!buf.name)
		return ERR_PTR(-ENOMEM);

	file = dentry_open(&path, O_RDONLY | O_DIRECTORY, current_cred());
	if (IS_ERR(file)) {
		lower = ERR_CAST(file);
		goto out;
	}

	err = iterate_dir(file, &buf.ctx);
	fput(file);
	if (err)
		lower = ERR_PTR(err);
	else if (buf.found)
		lower = lookup_noperm_unlocked(&QSTR(buf.name), lower_dir);
out:
	kfree(buf.name);
	return lower;
}

struct dentry *sdcardfs_lookup(struct inode *dir, struct dentry *dentry,
			       unsigned int flags)
{
	struct qstr name = QSTR_LEN(dentry->d_name.name, dentry->d_name.len);
	struct dentry *lower_dir, *lower, *found, *ret;
	struct super_block *sb = dir->i_sb;
	const struct cred *old_cred;
	struct inode *inode = NULL;
	int err;

	if (dentry->d_name.len > NAME_MAX)
		return ERR_PTR(-ENAMETOOLONG);

	if (!check_caller_access_to_name(dir, &dentry->d_name))
		return ERR_PTR(-EACCES);

	old_cred = override_fsids(dir);
	if (!old_cred)
		return ERR_PTR(-ENOMEM);

	lower_dir = sdcardfs_get_lower(dentry->d_parent);
	lower = lookup_noperm_unlocked(&name, lower_dir);
	if (!IS_ERR(lower) && d_is_negative(lower)) {
		found = sdcardfs_lookup_ci(sb, lower_dir, &dentry->d_name);
		if (found) {
			dput(lower);
			lower = found;
		}
	}
	dput(lower_dir);
	if (IS_ERR(lower)) {
		ret = ERR_CAST(lower);
		goto out;
	}

	if (d_is_positive(lower)) {
		/* do not cross into another file system */
		if (d_inode(lower)->i_sb != sdcardfs_lower_inode(dir)->i_sb)
			inode = ERR_PTR(-EXDEV);
		else
			inode = sdcardfs_iget(sb, d_inode(lower));
		if (IS_ERR(inode)) {
			dput(lower);
			ret = ERR_CAST(inode);
			goto out;
		}

		get_derived_permission(dir, inode, &dentry->d_name);
		fixup_lower_attrs(sb, inode, lower, dentry->d_name.name, 0,
				  false);
		sdcardfs_copy_attrs(inode);
	}

	err = new_dentry_private_data(dentry, lower);
	if (err) {
		dput(lower);
		iput(inode);
		ret = ERR_PTR(err);
		goto out;
	}

	ret = d_splice_alias(inode, dentry);
	if (!IS_ERR_OR_NULL(ret))
		/* A directory that was moved below this mount */
		sdcardfs_set_lower(ret, sdcardfs_get_lower(dentry));
out:
	revert_fsids(old_cred);
	return ret;
}
