// SPDX-License-Identifier: GPL-2.0
/*
 * Legacy schedtune cgroup controller
 *
 * Android moved from schedtune to uclamp with v5.4. Vendor images for older
 * kernels still sort their tasks into the groups below /dev/stune, and derive
 * the scheduling policy of a task from its group. Provide the hierarchy and
 * keep the values. They have no effect on the scheduler, uclamp does that.
 */

#include <linux/cgroup.h>
#include <linux/slab.h>

struct schedtune {
	struct cgroup_subsys_state css;
	s64 boost;
	u64 prefer_idle;
};

static struct schedtune *css_st(struct cgroup_subsys_state *css)
{
	return container_of(css, struct schedtune, css);
}

static s64 boost_read(struct cgroup_subsys_state *css, struct cftype *cft)
{
	return READ_ONCE(css_st(css)->boost);
}

static int boost_write(struct cgroup_subsys_state *css, struct cftype *cft,
		       s64 boost)
{
	if (boost < -100 || boost > 100)
		return -EINVAL;

	WRITE_ONCE(css_st(css)->boost, boost);
	return 0;
}

static u64 prefer_idle_read(struct cgroup_subsys_state *css,
			    struct cftype *cft)
{
	return READ_ONCE(css_st(css)->prefer_idle);
}

static int prefer_idle_write(struct cgroup_subsys_state *css,
			     struct cftype *cft, u64 prefer_idle)
{
	WRITE_ONCE(css_st(css)->prefer_idle, !!prefer_idle);
	return 0;
}

static struct cftype schedtune_files[] = {
	{
		.name = "boost",
		.read_s64 = boost_read,
		.write_s64 = boost_write,
	},
	{
		.name = "prefer_idle",
		.read_u64 = prefer_idle_read,
		.write_u64 = prefer_idle_write,
	},
	{ }	/* terminate */
};

static struct cgroup_subsys_state *
schedtune_css_alloc(struct cgroup_subsys_state *parent_css)
{
	struct schedtune *st;

	st = kzalloc(sizeof(*st), GFP_KERNEL);
	if (!st)
		return ERR_PTR(-ENOMEM);

	return &st->css;
}

static void schedtune_css_free(struct cgroup_subsys_state *css)
{
	kfree(css_st(css));
}

struct cgroup_subsys schedtune_cgrp_subsys = {
	.css_alloc	= schedtune_css_alloc,
	.css_free	= schedtune_css_free,
	.legacy_cftypes	= schedtune_files,
};
