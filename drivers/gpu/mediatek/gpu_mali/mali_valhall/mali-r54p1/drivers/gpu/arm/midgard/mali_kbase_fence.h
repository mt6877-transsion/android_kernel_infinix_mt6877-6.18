/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _KBASE_FENCE_H_
#define _KBASE_FENCE_H_

#if IS_ENABLED(CONFIG_SYNC_FILE)

#include "mali_kbase.h"

#include <linux/list.h>
#include <linux/version_compat_defs.h>

extern const struct dma_fence_ops kbase_fence_ops;

struct dma_fence *kbase_fence_out_new(struct kbase_jd_atom *katom);

#if IS_ENABLED(CONFIG_SYNC_FILE)

#define kbase_fence_fence_in_set(katom, fence)        \
	do {                                          \
		WARN_ON((katom)->dma_fence.fence_in); \
		(katom)->dma_fence.fence_in = fence;  \
	} while (0)
#endif

static inline void kbase_fence_out_remove(struct kbase_jd_atom *katom)
{
	if (katom->dma_fence.fence) {
		dma_fence_put(katom->dma_fence.fence);
		katom->dma_fence.fence = NULL;
	}
}

#if IS_ENABLED(CONFIG_SYNC_FILE)

static inline void kbase_fence_in_remove(struct kbase_jd_atom *katom)
{
	if (katom->dma_fence.fence_in) {
		dma_fence_put(katom->dma_fence.fence_in);
		katom->dma_fence.fence_in = NULL;
	}
}
#endif

static inline bool kbase_fence_out_is_ours(struct kbase_jd_atom *katom)
{
	return katom->dma_fence.fence && katom->dma_fence.fence->ops == &kbase_fence_ops;
}

static inline int kbase_fence_out_signal(struct kbase_jd_atom *katom, int status)
{
	if (status)
		dma_fence_set_error_helper(katom->dma_fence.fence, status);
	return dma_fence_signal(katom->dma_fence.fence);
}

#if IS_ENABLED(CONFIG_SYNC_FILE)

#define kbase_fence_in_get(katom) dma_fence_get((katom)->dma_fence.fence_in)
#endif

#define kbase_fence_out_get(katom) dma_fence_get((katom)->dma_fence.fence)

#define kbase_fence_get(fence_info) dma_fence_get((fence_info)->fence)

static inline void kbase_fence_put(struct dma_fence *fence)
{
	dma_fence_put(fence);
}

#endif

#endif
