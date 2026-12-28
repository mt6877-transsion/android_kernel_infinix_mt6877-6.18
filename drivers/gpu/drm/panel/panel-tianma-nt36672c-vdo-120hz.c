// SPDX-License-Identifier: GPL-2.0
/*
 * Tianma 1080x2460 video mode panel with the Novatek NT36672C controller
 *
 * Copyright (c) 2019 MediaTek Inc.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/of.h>

#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>
#include <video/mipi_display.h>

#include "../mediatek/mtk_drm_graphics_base.h"
#include "../mediatek/mtk_panel_ext.h"

/* htotal * vtotal * refresh rate, the same for all three modes */
#define PANEL_CLOCK		347868
#define PANEL_WIDTH		1080
#define PANEL_HEIGHT		2460
#define PHYSICAL_WIDTH_UM	69174
#define PHYSICAL_HEIGHT_UM	157563
#define DATA_RATE		906

#define HFP			22
#define HSA			20
#define HBP			22
#define VSA			2
#define VBP			18

/* The controller needs this long between power-off and the next power-on. */
#define POWER_CYCLE_MS		30

struct tianma_bias {
	u8 num_regs;
	u8 regs[4][2];
};

struct tianma {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct drm_connector *connector;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *enp_gpio;
	struct gpio_desc *enn_gpio;
	const struct tianma_bias *bias;
	ktime_t off_time;
	bool prepared;
};

struct tianma_cmd {
	u8 len;
	u8 data[6];
};

/* Commands below 0xb0 go out as DCS writes, the others as generic writes. */
static const struct tianma_cmd tianma_init_cmds[] = {
	{ 2, { 0xff, 0x10 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x36, 0x00 } },
	{ 6, { 0x3b, 0x03, 0x14, 0x36, 0x04, 0x04 } },
	{ 2, { 0xb0, 0x00 } },
	{ 2, { 0xc0, 0x03 } },
	{ 3, { 0xc2, 0x1b, 0xa0 } },
	{ 2, { 0xe9, 0x00 } },
	{ 2, { 0xff, 0x20 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x01, 0x66 } },
	{ 2, { 0x06, 0x64 } },
	{ 2, { 0x07, 0x28 } },
	{ 2, { 0x17, 0x55 } },
	{ 2, { 0x1b, 0x01 } },
	{ 2, { 0x2d, 0x00 } },
	{ 2, { 0x2f, 0x00 } },
	{ 2, { 0x5c, 0x90 } },
	{ 2, { 0x5e, 0xe6 } },
	{ 2, { 0x69, 0xd0 } },
	{ 2, { 0x6c, 0x77 } },
	{ 2, { 0x6d, 0x77 } },
	{ 2, { 0x95, 0xd1 } },
	{ 2, { 0x96, 0xd1 } },
	{ 2, { 0xf2, 0x65 } },
	{ 2, { 0xf3, 0x54 } },
	{ 2, { 0xf4, 0x65 } },
	{ 2, { 0xf5, 0x54 } },
	{ 2, { 0xf6, 0x65 } },
	{ 2, { 0xf7, 0x54 } },
	{ 2, { 0xf8, 0x65 } },
	{ 2, { 0xf9, 0x54 } },
	{ 2, { 0xff, 0x23 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x07, 0x20 } },
	{ 2, { 0x08, 0x07 } },
	{ 2, { 0x09, 0x04 } },
	{ 2, { 0xff, 0x24 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x00, 0x20 } },
	{ 2, { 0x01, 0x20 } },
	{ 2, { 0x02, 0x20 } },
	{ 2, { 0x03, 0x13 } },
	{ 2, { 0x04, 0x15 } },
	{ 2, { 0x05, 0x17 } },
	{ 2, { 0x06, 0x20 } },
	{ 2, { 0x07, 0x20 } },
	{ 2, { 0x08, 0x20 } },
	{ 2, { 0x09, 0x26 } },
	{ 2, { 0x0a, 0x27 } },
	{ 2, { 0x0b, 0x28 } },
	{ 2, { 0x0c, 0x24 } },
	{ 2, { 0x0d, 0x01 } },
	{ 2, { 0x0e, 0x2f } },
	{ 2, { 0x0f, 0x2d } },
	{ 2, { 0x10, 0x2e } },
	{ 2, { 0x11, 0x2c } },
	{ 2, { 0x12, 0x8b } },
	{ 2, { 0x13, 0x8c } },
	{ 2, { 0x14, 0x20 } },
	{ 2, { 0x15, 0x20 } },
	{ 2, { 0x16, 0x0f } },
	{ 2, { 0x17, 0x22 } },
	{ 2, { 0x18, 0x20 } },
	{ 2, { 0x19, 0x20 } },
	{ 2, { 0x1a, 0x20 } },
	{ 2, { 0x1b, 0x13 } },
	{ 2, { 0x1c, 0x15 } },
	{ 2, { 0x1d, 0x17 } },
	{ 2, { 0x1e, 0x20 } },
	{ 2, { 0x1f, 0x20 } },
	{ 2, { 0x20, 0x20 } },
	{ 2, { 0x21, 0x26 } },
	{ 2, { 0x22, 0x27 } },
	{ 2, { 0x23, 0x28 } },
	{ 2, { 0x24, 0x24 } },
	{ 2, { 0x25, 0x01 } },
	{ 2, { 0x26, 0x2f } },
	{ 2, { 0x27, 0x2d } },
	{ 2, { 0x28, 0x2e } },
	{ 2, { 0x29, 0x2c } },
	{ 2, { 0x2a, 0x8b } },
	{ 2, { 0x2b, 0x8c } },
	{ 2, { 0x2d, 0x20 } },
	{ 2, { 0x2f, 0x20 } },
	{ 2, { 0x30, 0x0f } },
	{ 2, { 0x31, 0x22 } },
	{ 2, { 0x32, 0x00 } },
	{ 2, { 0x33, 0x03 } },
	{ 2, { 0x35, 0x01 } },
	{ 2, { 0x36, 0x01 } },
	{ 2, { 0x4d, 0x01 } },
	{ 2, { 0x4e, 0x32 } },
	{ 2, { 0x4f, 0x32 } },
	{ 2, { 0x53, 0x32 } },
	{ 2, { 0x71, 0x28 } },
	{ 2, { 0x77, 0x80 } },
	{ 2, { 0x79, 0x04 } },
	{ 2, { 0x7a, 0x03 } },
	{ 2, { 0x7b, 0x8d } },
	{ 2, { 0x7d, 0x03 } },
	{ 2, { 0x80, 0x03 } },
	{ 2, { 0x81, 0x03 } },
	{ 2, { 0x82, 0x13 } },
	{ 2, { 0x83, 0x31 } },
	{ 2, { 0x84, 0x22 } },
	{ 2, { 0x85, 0x13 } },
	{ 2, { 0x86, 0x31 } },
	{ 2, { 0x87, 0x22 } },
	{ 2, { 0x90, 0x13 } },
	{ 2, { 0x91, 0x31 } },
	{ 2, { 0x92, 0x22 } },
	{ 2, { 0x93, 0x13 } },
	{ 2, { 0x94, 0x31 } },
	{ 2, { 0x95, 0x22 } },
	{ 2, { 0x9c, 0xf4 } },
	{ 2, { 0x9d, 0x01 } },
	{ 2, { 0xa0, 0x0d } },
	{ 2, { 0xa2, 0x0d } },
	{ 2, { 0xa3, 0x03 } },
	{ 2, { 0xa4, 0x03 } },
	{ 2, { 0xa5, 0x03 } },
	{ 2, { 0xc4, 0x40 } },
	{ 2, { 0xc6, 0xc0 } },
	{ 2, { 0xc9, 0x00 } },
	{ 2, { 0xd9, 0x80 } },
	{ 2, { 0xe9, 0x03 } },
	{ 2, { 0xff, 0x25 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x0f, 0x1b } },
	{ 2, { 0x18, 0x20 } },
	{ 2, { 0x19, 0xe4 } },
	{ 2, { 0x21, 0x40 } },
	{ 2, { 0x66, 0x40 } },
	{ 2, { 0x67, 0x29 } },
	{ 2, { 0x68, 0x50 } },
	{ 2, { 0x69, 0x60 } },
	{ 2, { 0x6b, 0x00 } },
	{ 2, { 0x71, 0x6d } },
	{ 2, { 0x77, 0x60 } },
	{ 2, { 0x78, 0xa5 } },
	{ 2, { 0x79, 0x7a } },
	{ 2, { 0x7d, 0x40 } },
	{ 2, { 0x7e, 0x2d } },
	{ 2, { 0xc0, 0x4d } },
	{ 2, { 0xc1, 0xa9 } },
	{ 2, { 0xc2, 0xd2 } },
	{ 2, { 0xc4, 0x11 } },
	{ 2, { 0xd6, 0x80 } },
	{ 2, { 0xd7, 0x82 } },
	{ 2, { 0xdd, 0x02 } },
	{ 2, { 0xda, 0x00 } },
	{ 2, { 0xe0, 0x00 } },
	{ 2, { 0xf0, 0x00 } },
	{ 2, { 0xf1, 0x04 } },
	{ 2, { 0xff, 0x26 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x00, 0x10 } },
	{ 2, { 0x01, 0xf0 } },
	{ 2, { 0x03, 0x00 } },
	{ 2, { 0x04, 0xf0 } },
	{ 2, { 0x05, 0x08 } },
	{ 2, { 0x06, 0x0e } },
	{ 2, { 0x08, 0x0e } },
	{ 2, { 0x14, 0x06 } },
	{ 2, { 0x15, 0x01 } },
	{ 2, { 0x74, 0xaf } },
	{ 2, { 0x81, 0x0d } },
	{ 2, { 0x83, 0x03 } },
	{ 2, { 0x84, 0x02 } },
	{ 2, { 0x85, 0x01 } },
	{ 2, { 0x86, 0x02 } },
	{ 2, { 0x87, 0x01 } },
	{ 2, { 0x88, 0x04 } },
	{ 2, { 0x8a, 0x1a } },
	{ 2, { 0x8b, 0x11 } },
	{ 2, { 0x8c, 0x23 } },
	{ 2, { 0x8d, 0x44 } },
	{ 2, { 0x8e, 0x32 } },
	{ 2, { 0x8f, 0x11 } },
	{ 2, { 0x90, 0x11 } },
	{ 2, { 0x91, 0x11 } },
	{ 2, { 0x9a, 0x80 } },
	{ 2, { 0x9b, 0x04 } },
	{ 2, { 0x9c, 0x00 } },
	{ 2, { 0x9d, 0x00 } },
	{ 2, { 0x9e, 0x00 } },
	{ 2, { 0xff, 0x27 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x01, 0x9c } },
	{ 2, { 0x20, 0x81 } },
	{ 2, { 0x21, 0x67 } },
	{ 2, { 0x25, 0x81 } },
	{ 2, { 0x26, 0xa1 } },
	{ 2, { 0x6e, 0x23 } },
	{ 2, { 0x6f, 0x01 } },
	{ 2, { 0x70, 0x00 } },
	{ 2, { 0x71, 0x00 } },
	{ 2, { 0x72, 0x00 } },
	{ 2, { 0x73, 0x21 } },
	{ 2, { 0x74, 0x03 } },
	{ 2, { 0x75, 0x00 } },
	{ 2, { 0x76, 0x00 } },
	{ 2, { 0x77, 0x00 } },
	{ 2, { 0x7d, 0x09 } },
	{ 2, { 0x7e, 0x9f } },
	{ 2, { 0x80, 0x23 } },
	{ 2, { 0x82, 0x09 } },
	{ 2, { 0x83, 0x9f } },
	{ 2, { 0x88, 0x03 } },
	{ 2, { 0x89, 0x01 } },
	{ 2, { 0xe3, 0x01 } },
	{ 2, { 0xe4, 0xdf } },
	{ 2, { 0xe5, 0x02 } },
	{ 2, { 0xe6, 0xce } },
	{ 2, { 0xe9, 0x02 } },
	{ 2, { 0xea, 0x2c } },
	{ 2, { 0xeb, 0x03 } },
	{ 2, { 0xec, 0x41 } },
	{ 2, { 0xff, 0x2a } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x00, 0x91 } },
	{ 2, { 0x03, 0x20 } },
	{ 2, { 0x04, 0x4c } },
	{ 2, { 0x07, 0x64 } },
	{ 2, { 0x0a, 0x70 } },
	{ 2, { 0x0c, 0x09 } },
	{ 2, { 0x0d, 0x40 } },
	{ 2, { 0x0e, 0x02 } },
	{ 2, { 0x0f, 0x00 } },
	{ 2, { 0x11, 0xf6 } },
	{ 2, { 0x15, 0x0f } },
	{ 2, { 0x16, 0x06 } },
	{ 2, { 0x19, 0x0e } },
	{ 2, { 0x1a, 0xda } },
	{ 2, { 0x1b, 0x14 } },
	{ 2, { 0x1d, 0x36 } },
	{ 2, { 0x1e, 0x36 } },
	{ 2, { 0x1f, 0x36 } },
	{ 2, { 0x20, 0x36 } },
	{ 2, { 0x28, 0xe9 } },
	{ 2, { 0x29, 0x15 } },
	{ 2, { 0x2a, 0xb2 } },
	{ 2, { 0x2b, 0x00 } },
	{ 2, { 0x2d, 0x06 } },
	{ 2, { 0x2f, 0x04 } },
	{ 2, { 0x30, 0x51 } },
	{ 2, { 0x31, 0x94 } },
	{ 2, { 0x33, 0x36 } },
	{ 2, { 0x34, 0xeb } },
	{ 2, { 0x35, 0x46 } },
	{ 2, { 0x36, 0x02 } },
	{ 2, { 0x37, 0xe4 } },
	{ 2, { 0x38, 0x4c } },
	{ 2, { 0x39, 0xfc } },
	{ 2, { 0x3a, 0x11 } },
	{ 2, { 0x45, 0x09 } },
	{ 2, { 0x46, 0x40 } },
	{ 2, { 0x47, 0x02 } },
	{ 2, { 0x48, 0x00 } },
	{ 2, { 0x4a, 0xf6 } },
	{ 2, { 0x4e, 0x0f } },
	{ 2, { 0x4f, 0x06 } },
	{ 2, { 0x52, 0x0e } },
	{ 2, { 0x53, 0xda } },
	{ 2, { 0x54, 0x14 } },
	{ 2, { 0x56, 0x36 } },
	{ 2, { 0x57, 0x4d } },
	{ 2, { 0x58, 0x4d } },
	{ 2, { 0x59, 0x4d } },
	{ 2, { 0x60, 0x80 } },
	{ 2, { 0x61, 0xec } },
	{ 2, { 0x62, 0x0c } },
	{ 2, { 0x63, 0x3d } },
	{ 2, { 0x65, 0x06 } },
	{ 2, { 0x66, 0x02 } },
	{ 2, { 0x67, 0x4a } },
	{ 2, { 0x68, 0xb0 } },
	{ 2, { 0x6a, 0x0d } },
	{ 2, { 0x6b, 0xee } },
	{ 2, { 0x6c, 0x32 } },
	{ 2, { 0x6d, 0x07 } },
	{ 2, { 0x6e, 0xe9 } },
	{ 2, { 0x6f, 0x36 } },
	{ 2, { 0x70, 0x03 } },
	{ 2, { 0x71, 0x4a } },
	{ 2, { 0x7a, 0x09 } },
	{ 2, { 0x7b, 0x40 } },
	{ 2, { 0x7f, 0xf6 } },
	{ 2, { 0x83, 0x0f } },
	{ 2, { 0x84, 0x06 } },
	{ 2, { 0x87, 0x0e } },
	{ 2, { 0x88, 0xda } },
	{ 2, { 0x89, 0x14 } },
	{ 2, { 0x8b, 0x36 } },
	{ 2, { 0x8c, 0x7c } },
	{ 2, { 0x8d, 0x7c } },
	{ 2, { 0x8e, 0x7c } },
	{ 2, { 0x95, 0x80 } },
	{ 2, { 0x96, 0xcc } },
	{ 2, { 0x97, 0x03 } },
	{ 2, { 0x98, 0xd0 } },
	{ 2, { 0x9a, 0x04 } },
	{ 2, { 0x9b, 0x01 } },
	{ 2, { 0x9c, 0x04 } },
	{ 2, { 0x9d, 0xa8 } },
	{ 2, { 0x9f, 0xb4 } },
	{ 2, { 0xa0, 0xce } },
	{ 2, { 0xa2, 0x1f } },
	{ 2, { 0xa3, 0xd5 } },
	{ 2, { 0xa4, 0xcb } },
	{ 2, { 0xa5, 0x21 } },
	{ 2, { 0xa6, 0xd3 } },
	{ 2, { 0xa7, 0x04 } },
	{ 2, { 0xff, 0x2c } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x00, 0x03 } },
	{ 2, { 0x01, 0x03 } },
	{ 2, { 0x02, 0x03 } },
	{ 2, { 0x03, 0x15 } },
	{ 2, { 0x04, 0x15 } },
	{ 2, { 0x05, 0x15 } },
	{ 2, { 0x0d, 0x01 } },
	{ 2, { 0x0e, 0x01 } },
	{ 2, { 0x17, 0x48 } },
	{ 2, { 0x18, 0x48 } },
	{ 2, { 0x19, 0x48 } },
	{ 2, { 0x2d, 0xaf } },
	{ 2, { 0x2f, 0x10 } },
	{ 2, { 0x30, 0xf0 } },
	{ 2, { 0x32, 0x00 } },
	{ 2, { 0x33, 0xf0 } },
	{ 2, { 0x35, 0x14 } },
	{ 2, { 0x37, 0x14 } },
	{ 2, { 0x4d, 0x15 } },
	{ 2, { 0x4e, 0x03 } },
	{ 2, { 0x4f, 0x03 } },
	{ 2, { 0x56, 0x22 } },
	{ 2, { 0x58, 0x22 } },
	{ 2, { 0x59, 0x22 } },
	{ 2, { 0x61, 0x01 } },
	{ 2, { 0x62, 0x01 } },
	{ 2, { 0x80, 0xaf } },
	{ 2, { 0x81, 0x10 } },
	{ 2, { 0x82, 0xf0 } },
	{ 2, { 0x84, 0x00 } },
	{ 2, { 0x85, 0xf0 } },
	{ 2, { 0x87, 0x20 } },
	{ 2, { 0x89, 0x20 } },
	{ 2, { 0x9d, 0x22 } },
	{ 2, { 0x9e, 0x04 } },
	{ 2, { 0x9f, 0x0a } },
	{ 2, { 0xff, 0xe0 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x35, 0x82 } },
	{ 2, { 0x85, 0x32 } },
	{ 2, { 0xff, 0xf0 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x1c, 0x01 } },
	{ 2, { 0x33, 0x01 } },
	{ 2, { 0x5a, 0x00 } },
	{ 2, { 0x9f, 0x19 } },
	{ 2, { 0xff, 0xd0 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x53, 0x22 } },
	{ 2, { 0x54, 0x02 } },
	{ 2, { 0xff, 0xc0 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x9c, 0x11 } },
	{ 2, { 0x9d, 0x11 } },
	{ 2, { 0xff, 0x2b } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0xb7, 0x17 } },
	{ 2, { 0xb8, 0x0c } },
	{ 2, { 0xc0, 0x03 } },
	{ 2, { 0xff, 0x25 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x18, 0x20 } },
	{ 2, { 0xff, 0x10 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0xc0, 0x03 } },
	{ 2, { 0xe9, 0x01 } },
};

static struct i2c_client *lcd_bias_client;

static inline struct tianma *panel_to_tianma(struct drm_panel *panel)
{
	return container_of(panel, struct tianma, panel);
}

static int lcd_bias_probe(struct i2c_client *client)
{
	lcd_bias_client = client;

	return 0;
}

static void lcd_bias_remove(struct i2c_client *client)
{
	lcd_bias_client = NULL;
}

static const struct of_device_id lcd_bias_of_match[] = {
	{ .compatible = "mediatek,i2c_lcd_bias" },
	{ }
};

static struct i2c_driver lcd_bias_driver = {
	.probe = lcd_bias_probe,
	.remove = lcd_bias_remove,
	.driver = {
		.name = "tianma-nt36672c-bias",
		.of_match_table = lcd_bias_of_match,
	},
};

static void tianma_set_bias(struct tianma *ctx)
{
	const struct tianma_bias *bias = ctx->bias;
	int i, ret;

	if (!lcd_bias_client) {
		dev_warn(&ctx->dsi->dev, "no bias supply, keeping its default voltage\n");
		return;
	}

	for (i = 0; i < bias->num_regs; i++) {
		ret = i2c_smbus_write_byte_data(lcd_bias_client, bias->regs[i][0],
						bias->regs[i][1]);
		if (ret < 0)
			dev_err(&ctx->dsi->dev, "bias register 0x%02x: %d\n",
				bias->regs[i][0], ret);
	}
}

static void tianma_power_off(struct tianma *ctx)
{
	gpiod_set_value_cansleep(ctx->enn_gpio, 0);
	usleep_range(2000, 2100);
	gpiod_set_value_cansleep(ctx->enp_gpio, 0);
	ctx->off_time = ktime_get();
}

static void tianma_power_on(struct tianma *ctx)
{
	s64 ms = ktime_ms_delta(ktime_get(), ctx->off_time);

	if (ms < POWER_CYCLE_MS)
		msleep(POWER_CYCLE_MS - ms);

	gpiod_set_value_cansleep(ctx->enp_gpio, 1);
	usleep_range(2000, 2100);
	gpiod_set_value_cansleep(ctx->enn_gpio, 1);
	tianma_set_bias(ctx);
}

static void tianma_reset(struct tianma *ctx)
{
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(10000, 15000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(11000, 12000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(13000, 14000);
}

static int tianma_init_sequence(struct tianma *ctx)
{
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };
	int i;

	for (i = 0; i < ARRAY_SIZE(tianma_init_cmds); i++) {
		const struct tianma_cmd *cmd = &tianma_init_cmds[i];

		if (cmd->data[0] < 0xb0)
			mipi_dsi_dcs_write_buffer_multi(&dsi_ctx, cmd->data, cmd->len);
		else
			mipi_dsi_generic_write_multi(&dsi_ctx, cmd->data, cmd->len);
	}

	mipi_dsi_dcs_exit_sleep_mode_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 100);
	mipi_dsi_dcs_set_display_on_multi(&dsi_ctx);
	mipi_dsi_msleep(&dsi_ctx, 20);

	return dsi_ctx.accum_err;
}

static int tianma_unprepare(struct drm_panel *panel)
{
	struct tianma *ctx = panel_to_tianma(panel);
	struct mipi_dsi_multi_context dsi_ctx = { .dsi = ctx->dsi };

	if (!ctx->prepared)
		return 0;

	mipi_dsi_dcs_set_display_off_multi(&dsi_ctx);
	mipi_dsi_dcs_enter_sleep_mode_multi(&dsi_ctx);
	msleep(120);
	tianma_power_off(ctx);
	ctx->prepared = false;

	return 0;
}

static int tianma_prepare(struct drm_panel *panel)
{
	struct tianma *ctx = panel_to_tianma(panel);
	int ret;

	if (ctx->prepared)
		return 0;

	tianma_power_on(ctx);
	tianma_reset(ctx);
	ret = tianma_init_sequence(ctx);
	if (ret < 0) {
		tianma_power_off(ctx);
		return ret;
	}
	ctx->prepared = true;

	return 0;
}

#define TIANMA_MODE(vfp) {						\
	.clock = PANEL_CLOCK,						\
	.hdisplay = PANEL_WIDTH,					\
	.hsync_start = PANEL_WIDTH + HFP,				\
	.hsync_end = PANEL_WIDTH + HFP + HSA,				\
	.htotal = PANEL_WIDTH + HFP + HSA + HBP,			\
	.vdisplay = PANEL_HEIGHT,					\
	.vsync_start = PANEL_HEIGHT + (vfp),				\
	.vsync_end = PANEL_HEIGHT + (vfp) + VSA,			\
	.vtotal = PANEL_HEIGHT + (vfp) + VSA + VBP,			\
	.width_mm = PHYSICAL_WIDTH_UM / 1000,				\
	.height_mm = PHYSICAL_HEIGHT_UM / 1000,				\
}

/* The refresh rate follows the vertical front porch. */
static const struct drm_display_mode tianma_modes[] = {
	TIANMA_MODE(54),	/* 120 Hz */
	TIANMA_MODE(899),	/* 90 Hz */
	TIANMA_MODE(2588),	/* 60 Hz */
};

#define TIANMA_EXT_PARAMS(fps) {					\
	.cust_esd_check = 1,						\
	.esd_check_enable = 1,						\
	.lcm_esd_check_table[0] = {					\
		.cmd = 0x0a,						\
		.count = 1,						\
		.para_list[0] = 0x9c,					\
	},								\
	.physical_width_um = PHYSICAL_WIDTH_UM,				\
	.physical_height_um = PHYSICAL_HEIGHT_UM,			\
	.output_mode = MTK_PANEL_DSC_SINGLE_PORT,			\
	.dsc_params = {							\
		.enable = 1,						\
		.ver = 17,						\
		.slice_mode = 1,					\
		.rgb_swap = 0,						\
		.dsc_cfg = 34,						\
		.rct_on = 1,						\
		.bit_per_channel = 8,					\
		.dsc_line_buf_depth = 9,				\
		.bp_enable = 1,						\
		.bit_per_pixel = 128,					\
		.pic_height = PANEL_HEIGHT,				\
		.pic_width = PANEL_WIDTH,				\
		.slice_height = 20,					\
		.slice_width = 540,					\
		.chunk_size = 540,					\
		.xmit_delay = 170,					\
		.dec_delay = 526,					\
		.scale_value = 32,					\
		.increment_interval = 113,				\
		.decrement_interval = 7,				\
		.line_bpg_offset = 12,					\
		.nfl_bpg_offset = 1294,					\
		.slice_bpg_offset = 1302,				\
		.initial_offset = 6144,					\
		.final_offset = 7072,					\
		.flatness_minqp = 3,					\
		.flatness_maxqp = 12,					\
		.rc_model_size = 8192,					\
		.rc_edge_factor = 6,					\
		.rc_quant_incr_limit0 = 11,				\
		.rc_quant_incr_limit1 = 11,				\
		.rc_tgt_offset_hi = 3,					\
		.rc_tgt_offset_lo = 3,					\
	},								\
	.dyn = {							\
		.data_rate = DATA_RATE,					\
	},								\
	.dyn_fps = {							\
		.vact_timing_fps = (fps),				\
	},								\
	.lfr_minimum_fps = 120,						\
	.data_rate = DATA_RATE,						\
}

static struct mtk_panel_params tianma_ext_params[] = {
	TIANMA_EXT_PARAMS(120),
	TIANMA_EXT_PARAMS(90),
	TIANMA_EXT_PARAMS(60),
};

static int tianma_get_modes(struct drm_panel *panel, struct drm_connector *connector)
{
	struct tianma *ctx = panel_to_tianma(panel);
	struct drm_display_mode *mode;
	int i;

	ctx->connector = connector;

	for (i = 0; i < ARRAY_SIZE(tianma_modes); i++) {
		mode = drm_mode_duplicate(connector->dev, &tianma_modes[i]);
		if (!mode)
			return -ENOMEM;

		drm_mode_set_name(mode);
		mode->type = DRM_MODE_TYPE_DRIVER;
		if (!i)
			mode->type |= DRM_MODE_TYPE_PREFERRED;
		drm_mode_probed_add(connector, mode);
	}

	connector->display_info.width_mm = tianma_modes[0].width_mm;
	connector->display_info.height_mm = tianma_modes[0].height_mm;

	return ARRAY_SIZE(tianma_modes);
}

static const struct drm_panel_funcs tianma_panel_funcs = {
	.unprepare = tianma_unprepare,
	.prepare = tianma_prepare,
	.get_modes = tianma_get_modes,
};

static int tianma_set_backlight_cmdq(void *dsi, dcs_write_gce cb, void *handle,
				     unsigned int level)
{
	u8 cmd[] = { MIPI_DCS_SET_DISPLAY_BRIGHTNESS, 0, 0 };

	if (!cb)
		return -EINVAL;

	/* The backlight is 12 bits wide, 8-bit callers are scaled up. */
	if (level > 4095)
		level = 4095;
	else if (level <= 255)
		level = level * 4095 / 255;

	cmd[1] = level >> 8;
	cmd[2] = level & 0xff;
	cb(dsi, handle, cmd, ARRAY_SIZE(cmd));

	return 0;
}

static int tianma_ext_param_set(struct drm_panel *panel, unsigned int mode)
{
	struct mtk_panel_ext *ext = find_panel_ext(panel);
	struct tianma *ctx = panel_to_tianma(panel);
	struct drm_display_mode *m;
	unsigned int i = 0;
	int j;

	if (!ext || !ctx->connector)
		return -EINVAL;

	list_for_each_entry(m, &ctx->connector->modes, head) {
		if (i++ != mode)
			continue;

		for (j = 0; j < ARRAY_SIZE(tianma_modes); j++) {
			if (m->vtotal != tianma_modes[j].vtotal)
				continue;
			ext->params = &tianma_ext_params[j];
			return 0;
		}
	}

	return -EINVAL;
}

static int tianma_ext_reset(struct drm_panel *panel, int on)
{
	struct tianma *ctx = panel_to_tianma(panel);

	gpiod_set_value_cansleep(ctx->reset_gpio, on);

	return 0;
}

static int tianma_ata_check(struct drm_panel *panel)
{
	struct tianma *ctx = panel_to_tianma(panel);
	u8 data = 0;
	int ret;

	ret = mipi_dsi_dcs_read(ctx->dsi, MIPI_DCS_GET_POWER_MODE, &data, 1);
	if (ret < 0) {
		dev_err(&ctx->dsi->dev, "failed to read the power mode: %d\n", ret);
		return 0;
	}

	return data == 0x9c;
}

static struct mtk_panel_funcs tianma_ext_funcs = {
	.set_backlight_cmdq = tianma_set_backlight_cmdq,
	.reset = tianma_ext_reset,
	.ata_check = tianma_ata_check,
	.ext_param_set = tianma_ext_param_set,
};

static int tianma_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct tianma *ctx;
	int ret;

	ctx = devm_drm_panel_alloc(dev, struct tianma, panel, &tianma_panel_funcs,
				   DRM_MODE_CONNECTOR_DSI);
	if (IS_ERR(ctx))
		return PTR_ERR(ctx);

	/* The bootloader leaves the panel running, so keep all lines asserted. */
	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio), "no reset GPIO\n");

	ctx->enp_gpio = devm_gpiod_get_index(dev, "bias", 0, GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->enp_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->enp_gpio), "no positive bias GPIO\n");

	ctx->enn_gpio = devm_gpiod_get_index(dev, "bias", 1, GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->enn_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->enn_gpio), "no negative bias GPIO\n");

	ctx->dsi = dsi;
	ctx->bias = of_device_get_match_data(dev);
	ctx->prepared = true;
	mipi_dsi_set_drvdata(dsi, ctx);

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_SYNC_PULSE |
			  MIPI_DSI_MODE_LPM | MIPI_DSI_MODE_NO_EOT_PACKET |
			  MIPI_DSI_CLOCK_NON_CONTINUOUS;

	drm_panel_add(&ctx->panel);

	ret = mipi_dsi_attach(dsi);
	if (ret < 0)
		goto err_remove_panel;

	ret = mtk_panel_ext_create(dev, &tianma_ext_params[0], &tianma_ext_funcs, &ctx->panel);
	if (ret < 0)
		goto err_detach;

	return 0;

err_detach:
	mipi_dsi_detach(dsi);
err_remove_panel:
	drm_panel_remove(&ctx->panel);

	return ret;
}

static void tianma_remove(struct mipi_dsi_device *dsi)
{
	struct tianma *ctx = mipi_dsi_get_drvdata(dsi);

	mipi_dsi_detach(dsi);
	drm_panel_remove(&ctx->panel);
}

/* VPOS and VNEG at 5.5 V, both outputs with the delays of the stock kernels */
static const struct tianma_bias x6815_bias = {
	.num_regs = 3,
	.regs = { { 0x00, 0x0f }, { 0x01, 0x0f }, { 0x03, 0x03 } },
};

static const struct tianma_bias x6815c_bias = {
	.num_regs = 4,
	.regs = { { 0x00, 0x0f }, { 0x01, 0x0f }, { 0x03, 0x33 }, { 0xff, 0x80 } },
};

static const struct of_device_id tianma_of_match[] = {
	{ .compatible = "nt36672c,fhdp,dsi,vdo,tm,tm,120hz,x6815", .data = &x6815_bias },
	{ .compatible = "nt36672c,fhdp,dsi,vdo,tm,tm,120hz,x6815c", .data = &x6815c_bias },
	{ }
};
MODULE_DEVICE_TABLE(of, tianma_of_match);

static struct mipi_dsi_driver tianma_driver = {
	.probe = tianma_probe,
	.remove = tianma_remove,
	.driver = {
		.name = "panel-tianma-nt36672c-vdo-120hz",
		.of_match_table = tianma_of_match,
	},
};

static int __init tianma_init(void)
{
	int ret;

	ret = i2c_add_driver(&lcd_bias_driver);
	if (ret)
		return ret;

	ret = mipi_dsi_driver_register(&tianma_driver);
	if (ret)
		i2c_del_driver(&lcd_bias_driver);

	return ret;
}
module_init(tianma_init);

static void __exit tianma_exit(void)
{
	mipi_dsi_driver_unregister(&tianma_driver);
	i2c_del_driver(&lcd_bias_driver);
}
module_exit(tianma_exit);

MODULE_AUTHOR("Elon Hsu <elon.hsu@mediatek.com>");
MODULE_DESCRIPTION("Tianma NT36672C 120 Hz video mode panel driver");
MODULE_LICENSE("GPL");
