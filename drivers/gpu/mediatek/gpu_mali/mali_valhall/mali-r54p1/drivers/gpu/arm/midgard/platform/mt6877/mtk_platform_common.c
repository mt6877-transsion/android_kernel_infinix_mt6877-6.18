// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2021 MediaTek Inc.
 *
 * Glue between kbase and the MediaTek GPU DVFS (GED), GPU frequency and
 * bandwidth monitor drivers.
 */

#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <mali_kbase.h>
#include <backend/gpu/mali_kbase_pm_internal.h>
#include <device/mali_kbase_device.h>
#include <ged_dvfs.h>
#include <gpu_bm.h>
#include <mtk_gpufreq.h>
#include <platform/mtk_platform_common.h>
#include <sspm_reservedmem_define.h>

static DEFINE_MUTEX(mfg_pm_lock);
static bool mfg_powered;
static struct kbase_device *mali_kbdev;
static struct proc_dir_entry *mtk_mali_root;

bool mtk_common_gpufreq_bringup(void)
{
	return mt_gpufreq_bringup();
}

bool mtk_common_pm_is_mfg_active(void)
{
	return READ_ONCE(mfg_powered);
}

void mtk_common_pm_mfg_active(void)
{
	mutex_lock(&mfg_pm_lock);
	WRITE_ONCE(mfg_powered, true);
	mutex_unlock(&mfg_pm_lock);
}

void mtk_common_pm_mfg_idle(void)
{
	mutex_lock(&mfg_pm_lock);
	WRITE_ONCE(mfg_powered, false);
	mutex_unlock(&mfg_pm_lock);
}

int mtk_common_gpufreq_commit(int opp_idx)
{
	int ret = -1;

	mutex_lock(&mfg_pm_lock);
	if (opp_idx >= 0 && mfg_powered)
		ret = mt_gpufreq_target(opp_idx, KIR_POLICY);
	mutex_unlock(&mfg_pm_lock);

	return ret;
}

int mtk_common_ged_dvfs_get_last_commit_idx(void)
{
#if IS_ENABLED(CONFIG_MTK_GPU_COMMON_DVFS)
	return (int)ged_dvfs_get_last_commit_idx();
#else
	return -1;
#endif
}

#if IS_ENABLED(CONFIG_MTK_GPU_COMMON_DVFS)
static struct GpuUtilization_Ex last_util;

extern void (*ged_dvfs_cal_gpu_utilization_ex_fp)(unsigned int *loading,
		unsigned int *block, unsigned int *idle, void *util_ex);
extern void (*ged_dvfs_gpu_freq_commit_fp)(unsigned long opp_idx,
		GED_DVFS_COMMIT_TYPE type, int *committed);

static void mtk_common_ged_dvfs_commit(unsigned long opp_idx,
				       GED_DVFS_COMMIT_TYPE type, int *committed)
{
	int ret = mtk_common_gpufreq_commit(opp_idx);

	if (committed)
		*committed = !ret;
}

static void mtk_common_cal_gpu_utilization_ex(unsigned int *loading,
					      unsigned int *block,
					      unsigned int *idle, void *util_ex)
{
	struct kbasep_pm_metrics *diff;
	u32 total;

	if (!mali_kbdev)
		return;

	diff = &mali_kbdev->pm.backend.metrics.dvfs_diff;
	kbase_pm_get_dvfs_metrics(mali_kbdev,
				  &mali_kbdev->pm.backend.metrics.dvfs_last, diff);

	total = max(diff->time_busy + diff->time_idle, 1u);
	last_util.util_active = (100 * diff->time_busy) / total;
	last_util.util_3d = (100 * diff->busy_gl_plus[0]) / total;
	last_util.util_ta =
		(100 * (diff->busy_gl_plus[1] + diff->busy_gl_plus[2])) / total;
	last_util.util_compute =
		(100 * (diff->busy_cl[0] + diff->busy_cl[1])) / total;

	*(struct GpuUtilization_Ex *)util_ex = last_util;

	if (loading)
		*loading = last_util.util_active;
	if (idle)
		*idle = 100 - last_util.util_active;
}

static int utilization_show(struct seq_file *m, void *v)
{
	seq_printf(m, "ACTIVE=%u 3D/TA/COMPUTE=%u/%u/%u OPP_IDX=%u MFG_PWR=%d\n",
		   last_util.util_active, last_util.util_3d, last_util.util_ta,
		   last_util.util_compute, mt_gpufreq_get_cur_freq_index(),
		   mtk_common_pm_is_mfg_active());

	return 0;
}
DEFINE_PROC_SHOW_ATTRIBUTE(utilization);
#endif

static int gpu_memory_show(struct seq_file *m, void *v)
{
	const struct list_head *kbdev_list = kbase_device_get_list();
	struct kbase_device *kbdev;
	struct kbase_context *kctx;

	list_for_each_entry(kbdev, kbdev_list, entry) {
		seq_printf(m, "%-16s  %10u\n", kbdev->devname,
			   atomic_read(&kbdev->memdev.used_pages));
		mutex_lock(&kbdev->kctx_list_lock);
		list_for_each_entry(kctx, &kbdev->kctx_list, kctx_list_link)
			seq_printf(m, "  kctx-0x%p %10u %10u\n", kctx,
				   atomic_read(&kctx->used_pages), kctx->tgid);
		mutex_unlock(&kbdev->kctx_list_lock);
	}
	kbase_device_put_list(kbdev_list);

	return 0;
}
DEFINE_PROC_SHOW_ATTRIBUTE(gpu_memory);

/* The job records of the bandwidth monitor live in memory reserved for the SSPM. */
static void mtk_common_bandwidth_init(struct kbase_device *kbdev)
{
	phys_addr_t size = sspm_reserve_mem_get_size(GPU_MEM_ID);
	void *virt = (void *)(uintptr_t)sspm_reserve_mem_get_virt(GPU_MEM_ID);

	if (!virt || !size) {
		dev_info(kbdev->dev, "no SSPM memory for the bandwidth monitor\n");
		return;
	}

	memset(virt, 0, size);
	kbdev->v1 = virt;
	kbdev->v1->version = 1;
	kbdev->job_status_addr.phyaddr = sspm_reserve_mem_get_phys(GPU_MEM_ID);
	kbdev->job_status_addr.size = size;
	MTKGPUQoS_setup(kbdev->v1, kbdev->job_status_addr.phyaddr, size);
}

int mtk_common_device_init(struct kbase_device *kbdev)
{
	if (mt_gpufreq_not_ready())
		return -EPROBE_DEFER;

	mali_kbdev = kbdev;
	mtk_common_bandwidth_init(kbdev);

	mtk_mali_root = proc_mkdir("mtk_mali", NULL);
	if (mtk_mali_root)
		proc_create("gpu_memory", 0444, mtk_mali_root, &gpu_memory_proc_ops);

#if IS_ENABLED(CONFIG_MTK_GPU_COMMON_DVFS)
	if (mtk_mali_root)
		proc_create("utilization", 0444, mtk_mali_root, &utilization_proc_ops);
	ged_dvfs_cal_gpu_utilization_ex_fp = mtk_common_cal_gpu_utilization_ex;
	ged_dvfs_gpu_freq_commit_fp = mtk_common_ged_dvfs_commit;
#endif

	return 0;
}

void mtk_common_device_term(struct kbase_device *kbdev)
{
#if IS_ENABLED(CONFIG_MTK_GPU_COMMON_DVFS)
	ged_dvfs_gpu_freq_commit_fp = NULL;
	ged_dvfs_cal_gpu_utilization_ex_fp = NULL;
#endif
	proc_remove(mtk_mali_root);
	mtk_mali_root = NULL;
	mali_kbdev = NULL;
}

#ifdef SHADER_PWR_CTL_WA
void mtk_common_clock_parking_lock(unsigned long *flags)
{
	mt_gpufreq_clock_parking_lock(flags);
}

void mtk_common_clock_parking_unlock(unsigned long *flags)
{
	mt_gpufreq_clock_parking_unlock(flags);
}

/* Called from the GPU interrupt handler too, do not sleep here. */
void mtk_common_clock_parking(int clksrc)
{
	if (mtk_common_pm_is_mfg_active())
		mt_gpufreq_clock_parking(clksrc);
}
#endif
