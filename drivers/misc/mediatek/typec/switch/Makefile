# SPDX-License-Identifier: GPL-2.0

ccflags-y += -I$(srctree)/drivers/usb/typec

ifeq ($(CONFIG_MTK_USB_TYPEC_U3_MUX), y)
obj-y += mux_switch.o
obj-y += fusb304.o
obj-y += ps5169.o
endif