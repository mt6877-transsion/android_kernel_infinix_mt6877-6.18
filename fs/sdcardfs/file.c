/*
 * fs/sdcardfs/file.c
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
#include <linux/backing-file.h>
#include <linux/fadvise.h>
#include <linux/falloc.h>
#include <linux/splice.h>

static void sdcardfs_file_accessed(struct file *file)
{
	struct inode *inode = file_inode(file);

	inode_set_atime_to_ts(inode,
			      inode_get_atime(sdcardfs_lower_inode(inode)));
}

static void sdcardfs_file_modified(struct file *file)
{
	struct inode *inode = file_inode(file);

	sdcardfs_copy_attrs(inode);
	fsstack_copy_inode_size(inode, sdcardfs_lower_inode(inode));
}

static void sdcardfs_end_write(struct kiocb *iocb, ssize_t ret)
{
	sdcardfs_file_modified(iocb->ki_filp);
}

static ssize_t sdcardfs_read_iter(struct kiocb *iocb, struct iov_iter *iter)
{
	struct file *lower_file = sdcardfs_lower_file(iocb->ki_filp);
	struct backing_file_ctx ctx = {
		.cred = lower_file->f_cred,
		.accessed = sdcardfs_file_accessed,
	};

	return backing_file_read_iter(lower_file, iter, iocb, iocb->ki_flags,
				      &ctx);
}

static ssize_t sdcardfs_write_iter(struct kiocb *iocb, struct iov_iter *iter)
{
	struct inode *inode = file_inode(iocb->ki_filp);
	struct file *lower_file = sdcardfs_lower_file(iocb->ki_filp);
	struct backing_file_ctx ctx = {
		.cred = lower_file->f_cred,
		.end_write = sdcardfs_end_write,
	};
	ssize_t ret;

	if (!check_min_free_space(inode->i_sb, iov_iter_count(iter)))
		return -ENOSPC;

	inode_lock(inode);
	ret = backing_file_write_iter(lower_file, iter, iocb, iocb->ki_flags,
				      &ctx);
	inode_unlock(inode);
	return ret;
}

static ssize_t sdcardfs_splice_read(struct file *in, loff_t *ppos,
				    struct pipe_inode_info *pipe, size_t len,
				    unsigned int flags)
{
	struct file *lower_file = sdcardfs_lower_file(in);
	struct backing_file_ctx ctx = {
		.cred = lower_file->f_cred,
		.accessed = sdcardfs_file_accessed,
	};
	struct kiocb iocb;
	ssize_t ret;

	init_sync_kiocb(&iocb, in);
	iocb.ki_pos = *ppos;
	ret = backing_file_splice_read(lower_file, &iocb, pipe, len, flags,
				       &ctx);
	*ppos = iocb.ki_pos;
	return ret;
}

static int sdcardfs_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct file *lower_file = sdcardfs_lower_file(file);
	struct backing_file_ctx ctx = {
		.cred = lower_file->f_cred,
		.accessed = sdcardfs_file_accessed,
	};

	return backing_file_mmap(lower_file, vma, &ctx);
}

static loff_t sdcardfs_llseek(struct file *file, loff_t offset, int whence)
{
	struct inode *inode = file_inode(file);
	struct file *lower_file = sdcardfs_lower_file(file);
	loff_t ret;

	inode_lock(inode);
	lower_file->f_pos = file->f_pos;
	ret = vfs_llseek(lower_file, offset, whence);
	file->f_pos = lower_file->f_pos;
	inode_unlock(inode);
	return ret;
}

static int sdcardfs_fsync(struct file *file, loff_t start, loff_t end,
			  int datasync)
{
	return vfs_fsync_range(sdcardfs_lower_file(file), start, end, datasync);
}

static long sdcardfs_fallocate(struct file *file, int mode, loff_t offset,
			       loff_t len)
{
	struct inode *inode = file_inode(file);
	struct file *lower_file = sdcardfs_lower_file(file);
	const struct cred *old_cred;
	int ret;

	inode_lock(inode);
	ret = file_remove_privs(file);
	if (!ret) {
		old_cred = override_creds(lower_file->f_cred);
		ret = vfs_fallocate(lower_file, mode, offset, len);
		revert_creds(old_cred);
		sdcardfs_file_modified(file);
	}
	inode_unlock(inode);
	return ret;
}

static int sdcardfs_fadvise(struct file *file, loff_t offset, loff_t len,
			    int advice)
{
	return vfs_fadvise(sdcardfs_lower_file(file), offset, len, advice);
}

static int sdcardfs_flush(struct file *file, fl_owner_t id)
{
	struct file *lower_file = sdcardfs_lower_file(file);

	if (lower_file->f_op->flush)
		return lower_file->f_op->flush(lower_file, id);
	return 0;
}

static long sdcardfs_ioctl(struct file *file, unsigned int cmd,
			   unsigned long arg)
{
	struct file *lower_file = sdcardfs_lower_file(file);
	const struct cred *old_cred;
	long ret;

	if (!lower_file->f_op->unlocked_ioctl)
		return -ENOTTY;

	old_cred = override_creds(lower_file->f_cred);
	ret = lower_file->f_op->unlocked_ioctl(lower_file, cmd, arg);
	revert_creds(old_cred);
	return ret;
}

#ifdef CONFIG_COMPAT
static long sdcardfs_compat_ioctl(struct file *file, unsigned int cmd,
				  unsigned long arg)
{
	struct file *lower_file = sdcardfs_lower_file(file);
	const struct cred *old_cred;
	long ret;

	if (!lower_file->f_op->compat_ioctl)
		return -ENOIOCTLCMD;

	old_cred = override_creds(lower_file->f_cred);
	ret = lower_file->f_op->compat_ioctl(lower_file, cmd, arg);
	revert_creds(old_cred);
	return ret;
}
#endif

static int sdcardfs_iterate(struct file *file, struct dir_context *ctx)
{
	struct file *lower_file = sdcardfs_lower_file(file);
	int err;

	lower_file->f_pos = ctx->pos;
	err = iterate_dir(lower_file, ctx);
	sdcardfs_file_accessed(file);
	return err;
}

static int sdcardfs_open(struct inode *inode, struct file *file)
{
	struct dentry *dentry = file->f_path.dentry;
	const struct cred *old_cred;
	struct file *lower_file;
	struct path lower_path;

	/* don't open unhashed/deleted files */
	if (d_unhashed(dentry))
		return -ENOENT;

	old_cred = override_fsids(inode);
	if (!old_cred)
		return -ENOMEM;

	lower_path.mnt = SDCARDFS_SB(inode->i_sb)->lower_mnt;
	lower_path.dentry = sdcardfs_get_lower(dentry);
	if (S_ISDIR(inode->i_mode))
		lower_file = dentry_open(&lower_path, file->f_flags,
					 current_cred());
	else
		lower_file = backing_file_open(&file->f_path, file->f_flags,
					       &lower_path, current_cred());
	dput(lower_path.dentry);
	revert_fsids(old_cred);

	if (IS_ERR(lower_file))
		return PTR_ERR(lower_file);

	file->private_data = lower_file;
	return 0;
}

static int sdcardfs_release(struct inode *inode, struct file *file)
{
	fput(sdcardfs_lower_file(file));
	return 0;
}

const struct file_operations sdcardfs_main_fops = {
	.owner		= THIS_MODULE,
	.open		= sdcardfs_open,
	.release	= sdcardfs_release,
	.llseek		= sdcardfs_llseek,
	.read_iter	= sdcardfs_read_iter,
	.write_iter	= sdcardfs_write_iter,
	.splice_read	= sdcardfs_splice_read,
	.splice_write	= iter_file_splice_write,
	.mmap		= sdcardfs_mmap,
	.flush		= sdcardfs_flush,
	.fsync		= sdcardfs_fsync,
	.fallocate	= sdcardfs_fallocate,
	.fadvise	= sdcardfs_fadvise,
	.unlocked_ioctl	= sdcardfs_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl	= sdcardfs_compat_ioctl,
#endif
};

const struct file_operations sdcardfs_dir_fops = {
	.owner		= THIS_MODULE,
	.open		= sdcardfs_open,
	.release	= sdcardfs_release,
	.llseek		= sdcardfs_llseek,
	.read		= generic_read_dir,
	.iterate_shared	= sdcardfs_iterate,
	.fsync		= sdcardfs_fsync,
	.unlocked_ioctl	= sdcardfs_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl	= sdcardfs_compat_ioctl,
#endif
};

/* All data lives in the page cache of the lower file */
const struct address_space_operations sdcardfs_aops = {
	.direct_IO	= noop_direct_IO,
};
