obj-y += mcupm_driver.o
obj-y += mcupm_timesync.o

ccflags-y += -I$(srctree)/drivers/misc/mediatek/include
ifeq ($(CONFIG_MACH_MT6877),y)
# MT6877 shares the interface of MT6853
ccflags-y += -I$(srctree)/drivers/misc/mediatek/mcupm/mt6853
else
ccflags-y += -I$(srctree)/drivers/misc/mediatek/mcupm/$(MTK_PLATFORM)
endif
ccflags-y += -I$(srctree)/drivers/misc/mediatek/base/power/$(CONFIG_MTK_PLATFORM)
ccflags-$(CONFIG_MTK_ENG_BUILD) += -DDEBUG
