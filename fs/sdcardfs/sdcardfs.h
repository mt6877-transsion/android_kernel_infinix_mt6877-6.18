/*
 * fs/sdcardfs/sdcardfs.h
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

#ifndef _SDCARDFS_H_
#define _SDCARDFS_H_

#include <linux/cred.h>
#include <linux/dcache.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/fs_stack.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/mm.h>
#include <linux/mount.h>
#include <linux/namei.h>
#include <linux/pagemap.h>
#include <linux/slab.h>
#include <linux/statfs.h>
#include <linux/string.h>
#include <linux/types.h>
#include "multiuser.h"

#undef pr_fmt
#define pr_fmt(fmt) "sdcardfs: " fmt

#define SDCARDFS_NAME "sdcardfs"
#define SDCARDFS_SUPER_MAGIC	0x5dca2df5

#define AID_ROOT             0
#define AID_SDCARD_RW     1015	/* external storage write access */
#define AID_MEDIA_RW      1023	/* internal media storage write access */
#define AID_MEDIA_OBB     1059	/* obb files */
#define AID_EXT_DATA_RW   1078	/* write access to all of Android/data */
#define AID_EXT_OBB_RW    1079	/* write access to all of Android/obb */

/*
 * Permission mode for a specific node. Controls how file permissions
 * are derived for children nodes.
 */
typedef enum {
	/* Nothing special; this node should just inherit from its parent. */
	PERM_INHERIT,
	/*
	 * This node is one level above a normal root; used for legacy layouts
	 * which use the first level to represent user_id.
	 */
	PERM_PRE_ROOT,
	/* This node is "/" */
	PERM_ROOT,
	/* This node is "/Android" */
	PERM_ANDROID,
	/* This node is "/Android/data" */
	PERM_ANDROID_DATA,
	/* This node is "/Android/obb" */
	PERM_ANDROID_OBB,
	/* This node is "/Android/media" */
	PERM_ANDROID_MEDIA,
	/* This node is "/Android/[data|media|obb]/[package]" */
	PERM_ANDROID_PACKAGE,
	/* This node is "/Android/[data|media|obb]/[package]/cache" */
	PERM_ANDROID_PACKAGE_CACHE,
} perm_t;

/*
 * State derived from the position in the hierarchy. It is shared: everything
 * below a package directory points to the data of that directory, so a change
 * of the owner reaches the whole tree at once.
 */
struct sdcardfs_inode_data {
	struct kref refcount;
	bool abandoned;

	perm_t perm;
	userid_t userid;
	uid_t d_uid;
	bool under_android;
	bool under_cache;
	bool under_obb;
};

struct sdcardfs_inode_info {
	struct inode *lower_inode;
	struct sdcardfs_inode_data *data;

	/* top folder for ownership */
	spinlock_t top_lock;
	struct sdcardfs_inode_data *top_data;

	struct inode vfs_inode;
};

struct sdcardfs_dentry_info {
	spinlock_t lock;	/* protects lower */
	struct dentry *lower;
};

struct sdcardfs_mount_options {
	uid_t fs_low_uid;
	gid_t fs_low_gid;
	userid_t fs_user_id;
	gid_t gid;
	umode_t mask;
	bool multiuser;
	bool gid_derivation;
	bool default_normal;
	bool unshared_obb;
	bool nocache;
	unsigned int reserved_mb;
};

struct sdcardfs_sb_info {
	struct super_block *sb;
	struct vfsmount *lower_mnt;	/* private clone */
	struct sdcardfs_mount_options options;
	struct list_head list;
};

static inline struct sdcardfs_inode_info *SDCARDFS_I(const struct inode *inode)
{
	return container_of(inode, struct sdcardfs_inode_info, vfs_inode);
}

static inline struct sdcardfs_dentry_info *SDCARDFS_D(const struct dentry *d)
{
	return d->d_fsdata;
}

static inline struct sdcardfs_sb_info *SDCARDFS_SB(const struct super_block *sb)
{
	return sb->s_fs_info;
}

static inline struct inode *sdcardfs_lower_inode(const struct inode *inode)
{
	return SDCARDFS_I(inode)->lower_inode;
}

/* Both files and directories keep the lower file here */
static inline struct file *sdcardfs_lower_file(const struct file *file)
{
	return file->private_data;
}

/* The caller has to dput() the result */
static inline struct dentry *sdcardfs_get_lower(const struct dentry *dentry)
{
	struct sdcardfs_dentry_info *info = SDCARDFS_D(dentry);
	struct dentry *lower;

	spin_lock(&info->lock);
	lower = dget(info->lower);
	spin_unlock(&info->lock);
	return lower;
}

/* Takes over the reference to lower */
static inline void sdcardfs_set_lower(const struct dentry *dentry,
				      struct dentry *lower)
{
	struct sdcardfs_dentry_info *info = SDCARDFS_D(dentry);
	struct dentry *old;

	spin_lock(&info->lock);
	old = info->lower;
	info->lower = lower;
	spin_unlock(&info->lock);
	dput(old);
}

static inline struct sdcardfs_inode_data *data_get(
		struct sdcardfs_inode_data *data)
{
	if (data)
		kref_get(&data->refcount);
	return data;
}

static inline struct sdcardfs_inode_data *top_data_get(
		struct sdcardfs_inode_info *info)
{
	struct sdcardfs_inode_data *top_data;

	spin_lock(&info->top_lock);
	top_data = data_get(info->top_data);
	spin_unlock(&info->top_lock);
	return top_data;
}

void data_release(struct kref *ref);

static inline void data_put(struct sdcardfs_inode_data *data)
{
	if (data)
		kref_put(&data->refcount, data_release);
}

/* Takes over the reference to new_top */
static inline void set_top(struct sdcardfs_inode_info *info,
			   struct sdcardfs_inode_data *new_top)
{
	struct sdcardfs_inode_data *old_top;

	spin_lock(&info->top_lock);
	old_top = info->top_data;
	info->top_data = new_top;
	spin_unlock(&info->top_lock);
	data_put(old_top);
}

static inline bool str_n_case_eq(const char *s1, const char *s2, size_t len)
{
	return !strncasecmp(s1, s2, len);
}

static inline bool qstr_case_eq(const struct qstr *q1, const struct qstr *q2)
{
	return q1->len == q2->len && str_n_case_eq(q1->name, q2->name, q2->len);
}

#define QSTR_LITERAL(string) QSTR_INIT(string, sizeof(string) - 1)

/* dentry.c */
extern const struct dentry_operations sdcardfs_ci_dops;

/* file.c */
extern const struct file_operations sdcardfs_main_fops;
extern const struct file_operations sdcardfs_dir_fops;
extern const struct address_space_operations sdcardfs_aops;

/* inode.c */
extern const struct inode_operations sdcardfs_main_iops;
extern const struct inode_operations sdcardfs_dir_iops;
const struct cred *override_fsids(struct inode *inode);
void revert_fsids(const struct cred *old_cred);
void sdcardfs_copy_attrs(struct inode *inode);

/* lookup.c */
int sdcardfs_init_dentry_cache(void);
void sdcardfs_destroy_dentry_cache(void);
int new_dentry_private_data(struct dentry *dentry, struct dentry *lower);
void free_dentry_private_data(struct dentry *dentry);
struct inode *sdcardfs_iget(struct super_block *sb, struct inode *lower_inode);
struct dentry *sdcardfs_lookup(struct inode *dir, struct dentry *dentry,
			       unsigned int flags);

/* super.c */
extern const struct super_operations sdcardfs_sops;
int sdcardfs_init_inode_cache(void);
void sdcardfs_destroy_inode_cache(void);
bool check_min_free_space(struct super_block *sb, size_t size);

/* main.c */
extern struct mutex sdcardfs_super_list_lock;
extern struct list_head sdcardfs_super_list;

/* packagelist.c */
appid_t get_appid(const char *app_name);
appid_t get_ext_gid(const char *app_name);
appid_t is_excluded(const char *app_name, userid_t userid);
int check_caller_access_to_name(struct inode *parent_node,
				const struct qstr *name);
int packagelist_init(void);
void packagelist_exit(void);

/* derived_perm.c */
#define BY_NAME		(1 << 0)
#define BY_USERID	(1 << 1)
struct limit_search {
	unsigned int flags;
	struct qstr name;
	userid_t userid;
};

void setup_derived_state(struct inode *inode, perm_t perm, userid_t userid,
			 uid_t uid);
void get_derived_permission(struct inode *dir, struct inode *inode,
			    const struct qstr *name);
void update_derived_attrs(struct inode *inode);
void fixup_perms_recursive(struct dentry *dentry, struct limit_search *limit);
void fixup_lower_attrs(struct super_block *sb, struct inode *inode,
		       struct dentry *lower, const char *name, umode_t mode,
		       bool have_write);

#endif	/* _SDCARDFS_H_ */
