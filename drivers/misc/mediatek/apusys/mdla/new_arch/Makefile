#
# Copyright (C) 2019 MediaTek Inc.
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License version 2 as
# published by the Free Software Foundation.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
#

ifeq ($(CONFIG_MACH_MT6893),y)
PWR_PLAT=mt6885
else ifeq ($(CONFIG_MACH_MT6877),y)
PWR_PLAT=mt6877
else
PWR_PLAT=$(MTK_PLATFORM)
endif


# ------------------------------------------------------------------------------
#  Initial flow
# ------------------------------------------------------------------------------
subdir-ccflags-y += -DINIT_MDLA_BY_SELF
#subdir-ccflags-y += -DBUILD_MODULE



# ------------------------------------------------------------------------------
# APUSYS ARCH : Legacy ARM version
# ------------------------------------------------------------------------------
subdir-ccflags-y += -DLEGACY_PROJ
ccflags-y += -I$(srctree)/drivers/misc/mediatek/apusys/include/
ccflags-y += -I$(srctree)/drivers/misc/mediatek/apusys/util/
ccflags-y += -I$(srctree)/drivers/misc/mediatek/apusys/power/2.0/
ccflags-y += -I$(srctree)/drivers/misc/mediatek/apusys/power/2.0/$(PWR_PLAT)/
ccflags-y += -I$(srctree)/drivers/misc/mediatek/apusys/midware/1.1/



# ------------------------------------------------------------------------------
# APUSYS ARCH : uP version
# ------------------------------------------------------------------------------
#subdir-ccflags-y += -DRV_COMP
#
#ccflags-y += -I$(obj)/../util/
#ccflags-y += -I$(obj)/../power/3.0/
#ccflags-y += -I$(obj)/../power/3.0/$(PWR_PLAT)/
#
## Replace old apusys_device (Path : apusys/include -> apusys/mdla/dummy/)
#ccflags-y += -I$(obj)/dummy/



ccflags-y += -I$(srctree)/$(src)

obj-y += mdla.o

mdla-y := \
	common/mdla_cmd_proc.o \
	common/mdla_driver.o \
	common/mdla_ioctl.o \
	common/mdla_main.o \
	common/mdla_power_ctrl.o \
	common/mdla_scheduler.o \
	interface/mdla_cmd_proc_v1_0.o \
	interface/mdla_cmd_proc_v1_x.o \
	interface/mdla_cmd_proc_v1_x_sched.o \
	interface/mdla_cmd_proc_v2_0.o \
	interface/mdla_cmd_proc_v2_0_hw_sched.o \
	interface/mdla_cmd_proc_v2_0_sw_sched.o \
	interface/mdla_power_ctrl_v1_0.o \
	interface/mdla_power_ctrl_v1_x.o \
	interface/mdla_power_ctrl_v2_0.o \
	platform/mdla_plat_device.o \
	platform/mdla_plat_driver.o \
	platform/rv/mdla_rv.o \
	platform/v1_0/mdla_irq_v1_0.o \
	platform/v1_0/mdla_pmu_v1_0.o \
	platform/v1_0/mdla_v1_0.o \
	platform/v1_x/mdla_irq_v1_x.o \
	platform/v1_x/mdla_pmu_v1_x.o \
	platform/v1_x/mdla_sched_v1_x.o \
	platform/v1_x/mdla_v1_x.o \
	platform/v2_0/mdla_irq_v2_0.o \
	platform/v2_0/mdla_pmu_v2_0.o \
	platform/v2_0/mdla_sched_v2_0.o \
	platform/v2_0/mdla_v2_0.o \
	utilities/mdla_debug.o \
	utilities/mdla_ipi.o \
	utilities/mdla_profile.o \
	utilities/mdla_trace.o \
	utilities/mdla_util.o
