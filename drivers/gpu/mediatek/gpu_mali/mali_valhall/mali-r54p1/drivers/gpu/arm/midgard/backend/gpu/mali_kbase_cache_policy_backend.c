// SPDX-License-Identifier: GPL-2.0
#include "backend/gpu/mali_kbase_cache_policy_backend.h"
#include <device/mali_kbase_device.h>

void kbase_cache_set_coherency_mode(struct kbase_device *kbdev, u32 mode)
{

	kbdev->current_gpu_coherency_mode = mode;

	kbase_reg_write32(kbdev, GPU_CONTROL_ENUM(COHERENCY_ENABLE), mode);
}

void kbase_amba_set_shareable_cache_support(struct kbase_device *kbdev)
{
}
