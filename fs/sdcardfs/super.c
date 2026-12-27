/*
 * fs/sdcardfs/super.c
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
#include <linux/seq_file.h>

static struct kmem_cache *sdcardfs_inode_cachep;
static struct kmem_cache *sdcardfs_inode_data_cachep;

void data_release(struct kref *ref)
{
	struct sdcardfs_inode_data *data =
		container_of(ref, struct sdcardfs_inode_data, refcount);

	kmem_cache_free(sdcardfs_inode_data_cachep, data);
}

static int sdcardfs_statfs(struct dentry *dentry, struct kstatfs *buf)
{
	struct sdcardfs_sb_info *sbi = SDCARDFS_SB(dentry->d_sb);
	struct path lower_path = { .mnt = sbi->lower_mnt };
	u64 reserved;
	int err;

	lower_path.dentry = sdcardfs_get_lower(dentry);
	err = vfs_statfs(&lower_path, buf);
	dput(lower_path.dentry);
	if (err)
		return err;

	if (sbi->options.reserved_mb && buf->f_bsize) {
		reserved = div64_u64((u64)sbi->options.reserved_mb << 20,
				     buf->f_bsize);
		buf->f_blocks -= min_t(u64, buf->f_blocks, reserved);
		buf->f_bavail -= min_t(u64, buf->f_bavail, reserved);
		/* Make reserved blocks invisible to media storage */
		buf->f_bfree = buf->f_bavail;
	}

	/* set return buf to our f/s to avoid confusing user-level utils */
	buf->f_type = SDCARDFS_SUPER_MAGIC;
	return 0;
}

/* Is there room for size bytes besides the reserved ones? */
bool check_min_free_space(struct super_block *sb, size_t size)
{
	struct sdcardfs_sb_info *sbi = SDCARDFS_SB(sb);
	struct path lower_path = { .mnt = sbi->lower_mnt };
	struct kstatfs statfs;
	int err;

	if (!sbi->options.reserved_mb)
		return true;

	lower_path.dentry = sdcardfs_get_lower(sb->s_root);
	err = vfs_statfs(&lower_path, &statfs);
	dput(lower_path.dentry);
	if (err)
		return false;

	return (u64)statfs.f_bavail * statfs.f_bsize >
	       ((u64)sbi->options.reserved_mb << 20) + size;
}

static void sdcardfs_evict_inode(struct inode *inode)
{
	struct sdcardfs_inode_info *info = SDCARDFS_I(inode);

	truncate_inode_pages_final(&inode->i_data);
	clear_inode(inode);
	set_top(info, NULL);
	/* Others may still have this inode as their top */
	info->data->abandoned = true;
	iput(info->lower_inode);
	info->lower_inode = NULL;
}

static struct inode *sdcardfs_alloc_inode(struct super_block *sb)
{
	struct sdcardfs_inode_info *info;
	struct sdcardfs_inode_data *data;

	info = alloc_inode_sb(sb, sdcardfs_inode_cachep, GFP_KERNEL);
	if (!info)
		return NULL;

	data = kmem_cache_zalloc(sdcardfs_inode_data_cachep, GFP_KERNEL);
	if (!data) {
		kmem_cache_free(sdcardfs_inode_cachep, info);
		return NULL;
	}

	kref_init(&data->refcount);
	info->lower_inode = NULL;
	info->data = data;
	info->top_data = data_get(data);
	spin_lock_init(&info->top_lock);

	return &info->vfs_inode;
}

static void sdcardfs_free_inode(struct inode *inode)
{
	struct sdcardfs_inode_info *info = SDCARDFS_I(inode);

	data_put(info->data);
	kmem_cache_free(sdcardfs_inode_cachep, info);
}

static void sdcardfs_destroy_inode(struct inode *inode)
{
	/* Only left if the inode never got to ->evict_inode() */
	set_top(SDCARDFS_I(inode), NULL);
}

static void init_once(void *obj)
{
	struct sdcardfs_inode_info *info = obj;

	inode_init_once(&info->vfs_inode);
}

int sdcardfs_init_inode_cache(void)
{
	sdcardfs_inode_cachep =
		kmem_cache_create("sdcardfs_inode_cache",
				  sizeof(struct sdcardfs_inode_info), 0,
				  SLAB_RECLAIM_ACCOUNT | SLAB_ACCOUNT,
				  init_once);
	if (!sdcardfs_inode_cachep)
		return -ENOMEM;

	sdcardfs_inode_data_cachep = KMEM_CACHE(sdcardfs_inode_data,
						SLAB_RECLAIM_ACCOUNT);
	if (!sdcardfs_inode_data_cachep) {
		kmem_cache_destroy(sdcardfs_inode_cachep);
		return -ENOMEM;
	}

	return 0;
}

void sdcardfs_destroy_inode_cache(void)
{
	/* Wait for the inodes that are freed with RCU */
	rcu_barrier();
	kmem_cache_destroy(sdcardfs_inode_data_cachep);
	kmem_cache_destroy(sdcardfs_inode_cachep);
}

static int sdcardfs_show_options(struct seq_file *m, struct dentry *root)
{
	struct sdcardfs_mount_options *opts = &SDCARDFS_SB(root->d_sb)->options;

	if (opts->fs_low_uid)
		seq_printf(m, ",fsuid=%u", opts->fs_low_uid);
	if (opts->fs_low_gid)
		seq_printf(m, ",fsgid=%u", opts->fs_low_gid);
	if (opts->gid)
		seq_printf(m, ",gid=%u", opts->gid);
	if (opts->multiuser)
		seq_puts(m, ",multiuser");
	if (opts->mask)
		seq_printf(m, ",mask=%u", opts->mask);
	if (opts->fs_user_id)
		seq_printf(m, ",userid=%u", opts->fs_user_id);
	if (opts->gid_derivation)
		seq_puts(m, ",derive_gid");
	if (opts->default_normal)
		seq_puts(m, ",default_normal");
	if (opts->reserved_mb)
		seq_printf(m, ",reserved_mb=%u", opts->reserved_mb);
	if (opts->nocache)
		seq_puts(m, ",nocache");
	if (opts->unshared_obb)
		seq_puts(m, ",unshared_obb");

	return 0;
}

const struct super_operations sdcardfs_sops = {
	.statfs		= sdcardfs_statfs,
	.evict_inode	= sdcardfs_evict_inode,
	.show_options	= sdcardfs_show_options,
	.alloc_inode	= sdcardfs_alloc_inode,
	.free_inode	= sdcardfs_free_inode,
	.destroy_inode	= sdcardfs_destroy_inode,
	/* An unused inode would keep the space of a removed lower file */
	.drop_inode	= inode_just_drop,
};
