// SPDX-License-Identifier: GPL-2.0
#include <linux/atomic.h>
#include <linux/list.h>
#include <mali_kbase_fence.h>
#include <mali_kbase.h>
#include <linux/compat/compat-dma-fence.h>

static const char *kbase_fence_get_driver_name(struct dma_fence *fence)
{
	CSTD_UNUSED(fence);

	return KBASE_DRV_NAME;
}

static const char *kbase_fence_get_timeline_name(struct dma_fence *fence)
{
	CSTD_UNUSED(fence);

	return KBASE_TIMELINE_NAME;
}

static bool kbase_fence_enable_signaling(struct dma_fence *fence)
{
	CSTD_UNUSED(fence);

	return true;
}

static void __maybe_unused kbase_fence_fence_value_str(struct dma_fence *fence, char *str,
						       int size)
{
	if (unlikely(!scnprintf(str, (size_t)size, "%llu", fence->seqno)))
		pr_err("Fail to encode fence seqno to string");
}

extern const struct dma_fence_ops kbase_fence_ops;
const struct dma_fence_ops kbase_fence_ops = { .wait = dma_fence_default_wait,
					       .get_driver_name = kbase_fence_get_driver_name,
					       .get_timeline_name = kbase_fence_get_timeline_name,
					       .enable_signaling = kbase_fence_enable_signaling,
					       MINDONE_DMA_FENCE_VALUE_STR(kbase_fence_fence_value_str)
};

KBASE_EXPORT_TEST_API(kbase_fence_ops);
