// SPDX-License-Identifier: GPL-2.0
#include "mali_kbase_pbha.h"

#include <device/mali_kbase_device.h>
#include <mali_kbase.h>

static bool read_setting_valid(unsigned int prod_model, unsigned int id, unsigned int read_setting)
{
	switch (id) {

	case SYSC_ALLOC_ID_R_OTHER:
	case SYSC_ALLOC_ID_R_CSF:
	case SYSC_ALLOC_ID_R_MMU:
	case SYSC_ALLOC_ID_R_TILER_VERT:
	case SYSC_ALLOC_ID_R_TILER_PTR:
	case SYSC_ALLOC_ID_R_TILER_INDEX:
	case SYSC_ALLOC_ID_R_TILER_OTHER:
	case SYSC_ALLOC_ID_R_IC:
	case SYSC_ALLOC_ID_R_ATTR:
	case SYSC_ALLOC_ID_R_SCM:
	case SYSC_ALLOC_ID_R_FSDC:
	case SYSC_ALLOC_ID_R_PLR:
	case SYSC_ALLOC_ID_R_TEX:
	case SYSC_ALLOC_ID_R_LSC:
		break;
	case SYSC_ALLOC_ID_R_VL:
		if (prod_model == GPU_ID_PRODUCT_TTIX)
			return false;
		break;
	default:
		return false;
	}

	switch (read_setting) {

	case SYSC_ALLOC_L2_ALLOC:
	case SYSC_ALLOC_NEVER_ALLOC:
	case SYSC_ALLOC_ALWAYS_ALLOC:
	case SYSC_ALLOC_PTL_ALLOC:
	case SYSC_ALLOC_L2_PTL_ALLOC:
		return true;
	default:
		return false;
	}

	return false;
}

static bool write_setting_valid(unsigned int prod_model, unsigned int id,
				unsigned int write_setting)
{
	CSTD_UNUSED(prod_model);
	switch (id) {

	case SYSC_ALLOC_ID_W_OTHER:
	case SYSC_ALLOC_ID_W_CSF:
	case SYSC_ALLOC_ID_W_PCB:
	case SYSC_ALLOC_ID_W_TILER_PTR:
	case SYSC_ALLOC_ID_W_TILER_VERT_PLIST:
	case SYSC_ALLOC_ID_W_TILER_OTHER:
	case SYSC_ALLOC_ID_W_L2_EVICT:
	case SYSC_ALLOC_ID_W_L2_FLUSH:
	case SYSC_ALLOC_ID_W_TIB_COLOR:
	case SYSC_ALLOC_ID_W_TIB_COLOR_AFBCH:
	case SYSC_ALLOC_ID_W_TIB_COLOR_AFBCB:
	case SYSC_ALLOC_ID_W_TIB_CRC:
	case SYSC_ALLOC_ID_W_TIB_DS:
	case SYSC_ALLOC_ID_W_TIB_DS_AFBCH:
	case SYSC_ALLOC_ID_W_TIB_DS_AFBCB:
	case SYSC_ALLOC_ID_W_LSC:
		break;
	default:
		return false;
	}

	switch (write_setting) {

	case SYSC_ALLOC_L2_ALLOC:
	case SYSC_ALLOC_NEVER_ALLOC:
	case SYSC_ALLOC_ALWAYS_ALLOC:
	case SYSC_ALLOC_PTL_ALLOC:
	case SYSC_ALLOC_L2_PTL_ALLOC:
		return true;
	default:
		return false;
	}

	return false;
}

struct settings_status {

	bool overall;

	bool read;

	bool write;
};

static struct settings_status settings_valid(unsigned int prod_model, unsigned int id,
					     unsigned int read_setting, unsigned int write_setting)
{
	struct settings_status valid = { .overall = (id < GPU_SYSC_ALLOC_COUNT * sizeof(u32)) };

	if (valid.overall) {
		valid.read = read_setting_valid(prod_model, id, read_setting);
		valid.write = write_setting_valid(prod_model, id, write_setting);
		valid.overall = valid.read || valid.write;
	}

	return valid;
}

bool kbasep_pbha_supported(struct kbase_device *kbdev)
{
	return kbdev->gpu_props.gpu_id.arch_id >= GPU_ID_ARCH_MAKE(11, 0, 3);
}

int kbase_pbha_record_settings(struct kbase_device *kbdev, bool runtime, unsigned int id,
			       unsigned int read_setting, unsigned int write_setting)
{
	struct settings_status const valid = settings_valid(kbdev->gpu_props.gpu_id.product_model,
							    id, read_setting, write_setting);

	if (valid.overall) {
		unsigned int const sysc_alloc_num = id / sizeof(u32);
		u32 modified_reg;

		CSTD_UNUSED(runtime);

		modified_reg = kbdev->sysc_alloc[sysc_alloc_num];

		switch (id % sizeof(u32)) {
		case 0:
			modified_reg = valid.read ? SYSC_ALLOC_R_SYSC_ALLOC0_SET(modified_reg,
										 read_setting) :
							  modified_reg;
			modified_reg = valid.write ? SYSC_ALLOC_W_SYSC_ALLOC0_SET(modified_reg,
										  write_setting) :
							   modified_reg;
			break;
		case 1:
			modified_reg = valid.read ? SYSC_ALLOC_R_SYSC_ALLOC1_SET(modified_reg,
										 read_setting) :
							  modified_reg;
			modified_reg = valid.write ? SYSC_ALLOC_W_SYSC_ALLOC1_SET(modified_reg,
										  write_setting) :
							   modified_reg;
			break;
		case 2:
			modified_reg = valid.read ? SYSC_ALLOC_R_SYSC_ALLOC2_SET(modified_reg,
										 read_setting) :
							  modified_reg;
			modified_reg = valid.write ? SYSC_ALLOC_W_SYSC_ALLOC2_SET(modified_reg,
										  write_setting) :
							   modified_reg;
			break;
		case 3:
			modified_reg = valid.read ? SYSC_ALLOC_R_SYSC_ALLOC3_SET(modified_reg,
										 read_setting) :
							  modified_reg;
			modified_reg = valid.write ? SYSC_ALLOC_W_SYSC_ALLOC3_SET(modified_reg,
										  write_setting) :
							   modified_reg;
			break;
		}

		kbdev->sysc_alloc[sysc_alloc_num] = modified_reg;
	}

	return valid.overall ? 0 : -EINVAL;
}

void kbase_pbha_write_settings(struct kbase_device *kbdev)
{
	CSTD_UNUSED(kbdev);
}

int kbase_pbha_read_dtb(struct kbase_device *kbdev)
{
	return 0;
}
