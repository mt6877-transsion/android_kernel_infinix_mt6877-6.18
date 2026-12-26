# SPDX-License-Identifier: GPL-2.0
ccflags-y += -DCONFIG_FSM_MISC
ccflags-y += -DCONFIG_FSM_SYSFS
ccflags-y += -DCONFIG_FSM_CODEC
ccflags-y += -DCONFIG_FSM_FIRMWARE
ccflags-y += -DCONFIG_FSM_I2C
ccflags-y += -DCONFIG_FSM_STEREO
ccflags-y += -DCONFIG_FSM_FS1801

snd-soc-fsm-objs := fsm_core.o
snd-soc-fsm-objs += fs1801.o
snd-soc-fsm-objs += fsm_i2c.o

obj-$(CONFIG_SND_SOC_FS16XX) += snd-soc-fsm.o
