// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2021 MediaTek Inc.
 */

#include <linux/mutex.h>
#include <mali_kbase.h>
#include <mali_kbase_config.h>
#include <mali_kbase_defs.h>
#include <ged_dvfs.h>
#include <mtk_gpufreq.h>
#include <platform/mtk_platform_common.h>
#include "mali_kbase_config_platform.h"

static DEFINE_MUTEX(mfg_lock);
static int last_opp_idx;

static void mtk_gpu_clock_notify(bool on)
{
#if IS_ENABLED(CONFIG_MTK_GPU_COMMON_DVFS)
	ged_dvfs_gpu_clock_switch_notify(on);
#endif
}

static int pm_callback_power_on(struct kbase_device *kbdev)
{
	int ret = 1;

	mutex_lock(&mfg_lock);

	if (mt_gpufreq_bringup()) {
		mtk_common_pm_mfg_active();
		goto out;
	}

	if (!mt_gpufreq_power_ctl_en()) {
		mtk_common_pm_mfg_active();
		mtk_gpu_clock_notify(true);
		goto out;
	}

	if (mtk_common_pm_is_mfg_active()) {
		ret = 0;
		goto out;
	}

	mt_gpufreq_power_control(POWER_ON, CG_ON, MTCMOS_ON, BUCK_ON);
	mt_gpufreq_set_timestamp();
	mt_gpufreq_set_gpm();

	/* DVFS requests are accepted from here on, restore the last frequency */
	mtk_common_pm_mfg_active();
	mtk_common_gpufreq_commit(last_opp_idx);
	mtk_gpu_clock_notify(true);
out:
	mutex_unlock(&mfg_lock);

	/* 1 tells kbase that the GPU lost its state */
	return ret;
}

static void pm_callback_power_off(struct kbase_device *kbdev)
{
	mutex_lock(&mfg_lock);

	if (mt_gpufreq_bringup() || !mt_gpufreq_power_ctl_en() ||
	    !mtk_common_pm_is_mfg_active())
		goto out;

	mtk_gpu_clock_notify(false);
	mtk_common_pm_mfg_idle();
	last_opp_idx = mtk_common_ged_dvfs_get_last_commit_idx();

	mt_gpufreq_check_bus_idle();
	mt_gpufreq_power_control(POWER_OFF, CG_OFF, MTCMOS_OFF, BUCK_OFF);
out:
	mutex_unlock(&mfg_lock);
}

static void pm_callback_power_suspend(struct kbase_device *kbdev)
{
	mutex_lock(&mfg_lock);
	if (mtk_common_pm_is_mfg_active())
		dev_info(kbdev->dev, "GPU is still powered at suspend\n");
	mutex_unlock(&mfg_lock);
}

struct kbase_pm_callback_conf pm_callbacks = {
	.power_on_callback = pm_callback_power_on,
	.power_off_callback = pm_callback_power_off,
	.power_suspend_callback = pm_callback_power_suspend,
};

static struct kbase_platform_config mt6877_platform_config;

struct kbase_platform_config *kbase_get_platform_config(void)
{
	return &mt6877_platform_config;
}
