/*
 * fs/sdcardfs/dentry.c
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
#include <linux/ctype.h>

/* The lower file system may have to check its dentry as well (fscrypt) */
static int sdcardfs_revalidate_lower(struct dentry *lower, unsigned int flags)
{
	struct name_snapshot n;
	struct dentry *parent;
	int ret;

	if (!(lower->d_flags & DCACHE_OP_REVALIDATE))
		return 1;

	parent = dget_parent(lower);
	take_dentry_name_snapshot(&n, lower);
	ret = lower->d_op->d_revalidate(d_inode(parent), &n.name, lower, flags);
	release_dentry_name_snapshot(&n);
	dput(parent);
	return ret;
}

/*
 * returns: -ERRNO if error (returned to user)
 *          0: tell VFS to invalidate dentry
 *          1: dentry is valid
 */
static int sdcardfs_d_revalidate(struct inode *dir, const struct qstr *name,
				 struct dentry *dentry, unsigned int flags)
{
	struct sdcardfs_inode_data *data;
	struct dentry *lower, *lower_parent;
	struct name_snapshot n;
	int ret = 0;

	if (flags & LOOKUP_RCU)
		return -ECHILD;

	/*
	 * Files are also created and removed below this mount. Look up names
	 * that did not exist again.
	 */
	if (d_really_is_negative(dentry))
		return 0;

	lower = sdcardfs_get_lower(dentry);
	lower_parent = dget_parent(lower);

	if (d_unhashed(lower) ||
	    d_inode(lower_parent) != sdcardfs_lower_inode(dir))
		goto out;

	ret = sdcardfs_revalidate_lower(lower, flags);
	if (ret <= 0)
		goto out;

	take_dentry_name_snapshot(&n, lower);
	ret = qstr_case_eq(name, &n.name);
	release_dentry_name_snapshot(&n);
	if (!ret)
		goto out;

	/* If our top's inode is gone, we may be out of date */
	data = top_data_get(SDCARDFS_I(d_inode(dentry)));
	if (!data || data->abandoned)
		ret = 0;
	data_put(data);
out:
	dput(lower_parent);
	dput(lower);
	return ret;
}

/* 1 = delete, 0 = cache */
static int sdcardfs_d_delete(const struct dentry *d)
{
	return SDCARDFS_SB(d->d_sb)->options.nocache;
}

static void sdcardfs_d_release(struct dentry *dentry)
{
	if (dentry->d_fsdata)
		free_dentry_private_data(dentry);
}

static int sdcardfs_hash_ci(const struct dentry *dentry, struct qstr *qstr)
{
	const unsigned char *name = qstr->name;
	unsigned int len = qstr->len;
	unsigned long hash = init_name_hash(dentry);

	while (len--)
		hash = partial_name_hash(tolower(*name++), hash);
	qstr->hash = end_name_hash(hash);

	return 0;
}

static int sdcardfs_cmp_ci(const struct dentry *dentry, unsigned int len,
			   const char *str, const struct qstr *name)
{
	return name->len != len || !str_n_case_eq(name->name, str, len);
}

static int sdcardfs_canonical_path(const struct path *path,
				   struct path *actual_path)
{
	actual_path->mnt = mntget(SDCARDFS_SB(path->dentry->d_sb)->lower_mnt);
	actual_path->dentry = sdcardfs_get_lower(path->dentry);
	return 0;
}

const struct dentry_operations sdcardfs_ci_dops = {
	.d_revalidate	= sdcardfs_d_revalidate,
	.d_delete	= sdcardfs_d_delete,
	.d_release	= sdcardfs_d_release,
	.d_hash		= sdcardfs_hash_ci,
	.d_compare	= sdcardfs_cmp_ci,
	.d_canonical_path = sdcardfs_canonical_path,
};
