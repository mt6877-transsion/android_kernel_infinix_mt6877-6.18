# SPDX-License-Identifier: GPL-2.0
# Copyright (c) 2013-2019 TRUSTONIC LIMITED

obj-y += mcDrvModule.o
mcDrvModule-y := admin.o client.o clientlib.o clock.o fastcall.o iwp.o \
		 logging.o main.o mcp.o mmu.o nq.o protocol.o session.o \
		 teeclientapi.o user.o

ccflags-y += -DNDEBUG -I$(src)
ccflags-$(CONFIG_TRUSTONIC_TEE_DEBUG) += -DDEBUG
