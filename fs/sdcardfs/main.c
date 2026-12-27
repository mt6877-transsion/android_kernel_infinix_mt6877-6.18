/*
 * fs/sdcardfs/main.c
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
#include <linux/fs_context.h>
#include <linux/fs_parser.h>
#include <linux/module.h>

DEFINE_MUTEX(sdcardfs_super_list_lock);
LIST_HEAD(sdcardfs_super_list);

enum {
	Opt_fsuid,
	Opt_fsgid,
	Opt_gid,
	Opt_debug,
	Opt_mask,
	Opt_multiuser,
	Opt_userid,
	Opt_reserved_mb,
	Opt_gid_derivation,
	Opt_default_normal,
	Opt_nocache,
	Opt_unshared_obb,
};

static const struct fs_parameter_spec sdcardfs_param_specs[] = {
	fsparam_u32("fsuid",		Opt_fsuid),
	fsparam_u32("fsgid",		Opt_fsgid),
	fsparam_u32("gid",		Opt_gid),
	fsparam_flag("debug",		Opt_debug),
	fsparam_u32("mask",		Opt_mask),
	fsparam_u32("userid",		Opt_userid),
	fsparam_flag("multiuser",	Opt_multiuser),
	fsparam_flag("derive_gid",	Opt_gid_derivation),
	fsparam_flag("default_normal",	Opt_default_normal),
	fsparam_flag("unshared_obb",	Opt_unshared_obb),
	fsparam_u32("reserved_mb",	Opt_reserved_mb),
	fsparam_flag("nocache",		Opt_nocache),
	{}
};

static int sdcardfs_parse_param(struct fs_context *fc,
				struct fs_parameter *param)
{
	struct sdcardfs_mount_options *opts = fc->fs_private;
	struct fs_parse_result result;
	int opt;

	opt = fs_parse(fc, sdcardfs_param_specs, param, &result);
	if (opt < 0)
		return opt;

	switch (opt) {
	case Opt_fsuid:
		opts->fs_low_uid = result.uint_32;
		break;
	case Opt_fsgid:
		opts->fs_low_gid = result.uint_32;
		break;
	case Opt_gid:
		opts->gid = result.uint_32;
		break;
	case Opt_mask:
		opts->mask = result.uint_32 & 0777;
		break;
	case Opt_userid:
		opts->fs_user_id = result.uint_32;
		break;
	case Opt_multiuser:
		opts->multiuser = true;
		break;
	case Opt_gid_derivation:
		opts->gid_derivation = true;
		break;
	case Opt_default_normal:
		opts->default_normal = true;
		break;
	case Opt_unshared_obb:
		opts->unshared_obb = true;
		break;
	case Opt_reserved_mb:
		opts->reserved_mb = result.uint_32;
		break;
	case Opt_nocache:
		opts->nocache = true;
		break;
	}

	return 0;
}

static int sdcardfs_fill_super(struct super_block *sb, struct fs_context *fc)
{
	struct sdcardfs_mount_options *opts = fc->fs_private;
	struct super_block *lower_sb;
	struct sdcardfs_sb_info *sbi;
	struct path lower_path;
	struct dentry *lower;
	struct inode *inode;
	int err;

	if (!fc->source)
		return invalf(fc, "No source specified");

	err = kern_path(fc->source, LOOKUP_FOLLOW | LOOKUP_DIRECTORY,
			&lower_path);
	if (err)
		return err;

	/* Freed by sdcardfs_kill_sb() from here on */
	sbi = kzalloc(sizeof(*sbi), GFP_KERNEL);
	if (!sbi) {
		err = -ENOMEM;
		goto out;
	}
	sbi->sb = sb;
	sbi->options = *opts;
	INIT_LIST_HEAD(&sbi->list);
	sb->s_fs_info = sbi;

	lower_sb = lower_path.dentry->d_sb;
	sb->s_stack_depth = lower_sb->s_stack_depth + 1;
	if (sb->s_stack_depth > FILESYSTEM_MAX_STACK_DEPTH) {
		err = invalf(fc, "Maximum stacking depth exceeded");
		goto out;
	}

	sbi->lower_mnt = clone_private_mount(&lower_path);
	if (IS_ERR(sbi->lower_mnt)) {
		err = PTR_ERR(sbi->lower_mnt);
		sbi->lower_mnt = NULL;
		goto out;
	}

	sb->s_magic = SDCARDFS_SUPER_MAGIC;
	sb->s_op = &sdcardfs_sops;
	sb->s_maxbytes = lower_sb->s_maxbytes;
	sb->s_blocksize = lower_sb->s_blocksize;
	sb->s_blocksize_bits = lower_sb->s_blocksize_bits;
	sb->s_time_gran = lower_sb->s_time_gran;
	sb->s_time_min = lower_sb->s_time_min;
	sb->s_time_max = lower_sb->s_time_max;
	set_default_d_op(sb, &sdcardfs_ci_dops);

	inode = sdcardfs_iget(sb, d_inode(lower_path.dentry));
	if (IS_ERR(inode)) {
		err = PTR_ERR(inode);
		goto out;
	}
	setup_derived_state(inode, opts->multiuser ? PERM_PRE_ROOT : PERM_ROOT,
			    opts->fs_user_id, AID_ROOT);
	sdcardfs_copy_attrs(inode);

	sb->s_root = d_make_root(inode);
	if (!sb->s_root) {
		err = -ENOMEM;
		goto out;
	}

	lower = dget(lower_path.dentry);
	err = new_dentry_private_data(sb->s_root, lower);
	if (err) {
		dput(lower);
		goto out;
	}

	mutex_lock(&sdcardfs_super_list_lock);
	list_add(&sbi->list, &sdcardfs_super_list);
	mutex_unlock(&sdcardfs_super_list_lock);

	pr_info("mounted on top of %s type %s\n", fc->source,
		lower_sb->s_type->name);
out:
	path_put(&lower_path);
	return err;
}

static int sdcardfs_get_tree(struct fs_context *fc)
{
	return get_tree_nodev(fc, sdcardfs_fill_super);
}

/*
 * The sdcard tool binds the first mount to the other views and remounts them
 * with the group and the mask of the view. All of them share the superblock,
 * so keep the options of the first one. Access for more than the owner of a
 * package is granted by the groups that Android has for it, see
 * update_derived_attrs().
 */
static int sdcardfs_reconfigure(struct fs_context *fc)
{
	return 0;
}

static void sdcardfs_free_fc(struct fs_context *fc)
{
	kfree(fc->fs_private);
}

static const struct fs_context_operations sdcardfs_context_ops = {
	.free		= sdcardfs_free_fc,
	.parse_param	= sdcardfs_parse_param,
	.get_tree	= sdcardfs_get_tree,
	.reconfigure	= sdcardfs_reconfigure,
};

static int sdcardfs_init_fs_context(struct fs_context *fc)
{
	struct sdcardfs_mount_options *opts;

	opts = kzalloc(sizeof(*opts), GFP_KERNEL);
	if (!opts)
		return -ENOMEM;

	/* by default, we use AID_MEDIA_RW as uid, gid */
	opts->fs_low_uid = AID_MEDIA_RW;
	opts->fs_low_gid = AID_MEDIA_RW;

	fc->fs_private = opts;
	fc->ops = &sdcardfs_context_ops;
	return 0;
}

static void sdcardfs_kill_sb(struct super_block *sb)
{
	struct sdcardfs_sb_info *sbi = SDCARDFS_SB(sb);

	if (sbi) {
		mutex_lock(&sdcardfs_super_list_lock);
		list_del_init(&sbi->list);
		mutex_unlock(&sdcardfs_super_list_lock);
	}

	kill_anon_super(sb);

	if (sbi) {
		if (sbi->lower_mnt)
			kern_unmount(sbi->lower_mnt);
		kfree(sbi);
	}
}

static struct file_system_type sdcardfs_fs_type = {
	.owner			= THIS_MODULE,
	.name			= SDCARDFS_NAME,
	.init_fs_context	= sdcardfs_init_fs_context,
	.parameters		= sdcardfs_param_specs,
	.kill_sb		= sdcardfs_kill_sb,
};
MODULE_ALIAS_FS(SDCARDFS_NAME);

static int __init init_sdcardfs_fs(void)
{
	int err;

	err = sdcardfs_init_inode_cache();
	if (err)
		return err;
	err = sdcardfs_init_dentry_cache();
	if (err)
		goto out_inode;
	err = packagelist_init();
	if (err)
		goto out_dentry;
	err = register_filesystem(&sdcardfs_fs_type);
	if (err)
		goto out_packagelist;

	return 0;

out_packagelist:
	packagelist_exit();
out_dentry:
	sdcardfs_destroy_dentry_cache();
out_inode:
	sdcardfs_destroy_inode_cache();
	return err;
}

static void __exit exit_sdcardfs_fs(void)
{
	unregister_filesystem(&sdcardfs_fs_type);
	packagelist_exit();
	sdcardfs_destroy_dentry_cache();
	sdcardfs_destroy_inode_cache();
}

/* Original wrapfs authors */
MODULE_AUTHOR("Erez Zadok, Filesystems and Storage Lab, Stony Brook University (http://www.fsl.cs.sunysb.edu/)");
/* Original sdcardfs authors */
MODULE_AUTHOR("Woojoong Lee, Daeho Jeong, Kitae Lee, Yeongjin Gil System Memory Lab., Samsung Electronics");
/* Maintainer until Android 11 */
MODULE_AUTHOR("Daniel Rosenberg, Google");
MODULE_DESCRIPTION("Sdcardfs");
MODULE_LICENSE("GPL");

module_init(init_sdcardfs_fs);
module_exit(exit_sdcardfs_fs);
