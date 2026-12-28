# SPDX-License-Identifier: GPL-2.0
# Copyright (C) 2020 MediaTek Inc.

mtk := $(srctree)/drivers/misc/mediatek

ccflags-y += -I$(srctree)/drivers/i2c/busses \
	     -I$(mtk)/camera/mt6877 \
	     -I$(mtk)/ccu/inc \
	     -I$(mtk)/mmdvfs \
	     -I$(mtk)/smi \
	     -I$(mtk)/include/mt-plat/mt6877/include/mach \
	     -I$(mtk)/imgsensor/inc \
	     -I$(src)/common/v1_1 \
	     -I$(src)/common/v1_1/camera_hw \
	     -I$(src)/mt6877/camera_hw \
	     -I$(src)/mt6877/seninf
ccflags-y += -DIMGSENSOR_MT6877 -DSENINF_USE_RPM -DDFS_CTRL_BY_OPP -DNEED_LATE_INITCALL
ccflags-y += -DS5KJN1_MIPI_RAW -DHI1631Q_MIPI_RAW -DGC02M1_MIPI_RAW -DGC02M1MACRO_MIPI_RAW
ccflags-y += -DS5KGM1ST_MIPI_RAW -DS5K3L6TELE_MIPI_RAW -DGC02M1B_MIPI_RAW

obj-y += imgsensor_mt6877.o
imgsensor_mt6877-y := \
	common/v1_1/h777_cameras.o \
	common/v1_1/h772_cameras.o \
	common/v1_1/imgsensor.o \
	common/v1_1/imgsensor_hw.o \
	common/v1_1/imgsensor_i2c.o \
	common/v1_1/imgsensor_legacy.o \
	common/v1_1/imgsensor_proc.o \
	common/v1_1/imgsensor_pwr_seq.o \
	common/v1_1/imgsensor_sensor_list.o \
	common/v1_1/seninf.o \
	common/v1_1/seninf_clk.o \
	common/v1_1/camera_hw/gpio/gpio.o \
	common/v1_1/camera_hw/mclk/mclk.o \
	common/v1_1/camera_hw/regulator/ext_ldo.o \
	common/v1_1/camera_hw/regulator/regulator.o \
	mt6877/camera_hw/imgsensor_cfg_table.o \
	mt6877/seninf/seninf_impl.o
