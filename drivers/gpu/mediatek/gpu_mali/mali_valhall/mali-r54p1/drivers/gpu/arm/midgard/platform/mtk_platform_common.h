/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2021 MediaTek Inc.
 */

#ifndef __MTK_PLATFORM_COMMON_H__
#define __MTK_PLATFORM_COMMON_H__

#include <linux/types.h>

struct kbase_device;

bool mtk_common_gpufreq_bringup(void);
bool mtk_common_pm_is_mfg_active(void);
void mtk_common_pm_mfg_active(void);
void mtk_common_pm_mfg_idle(void);

int mtk_common_gpufreq_commit(int opp_idx);
int mtk_common_ged_dvfs_get_last_commit_idx(void);

int mtk_common_device_init(struct kbase_device *kbdev);
void mtk_common_device_term(struct kbase_device *kbdev);

#ifdef SHADER_PWR_CTL_WA
/* GPU clock sources of mt_gpufreq_clock_parking() */
#define MTK_GPU_CLOCK_MAIN	0
#define MTK_GPU_CLOCK_SUB2	2	/* 26 MHz */

void mtk_common_clock_parking_lock(unsigned long *flags);
void mtk_common_clock_parking_unlock(unsigned long *flags);
void mtk_common_clock_parking(int clksrc);
#endif

#endif /* __MTK_PLATFORM_COMMON_H__ */
