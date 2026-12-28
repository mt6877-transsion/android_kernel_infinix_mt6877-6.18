// SPDX-License-Identifier: GPL-2.0
/*
 * Awinic AW36516 dual-LED flash driver, used as the rear flash of the
 * Infinix X6815 and X6815B.
 */

#define pr_fmt(fmt) "flashlights-aw36516: " fmt

#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/workqueue.h>

#include "flashlight.h"
#include "flashlight-core.h"

#define AW36516_NAME		"flashlights-aw36516"

#define AW36516_REG_ENABLE	0x01
#define AW36516_REG_FLASH(ch)	(0x03 + (ch))
#define AW36516_REG_TORCH(ch)	(0x05 + (ch))
#define AW36516_REG_TIMING	0x08
#define AW36516_REG_FLAG1	0x0a
#define AW36516_REG_FLAG2	0x0b

#define AW36516_EN_LED(ch)	BIT(ch)
#define AW36516_EN_MASK		0x03
#define AW36516_MODE_TORCH	0x08
#define AW36516_MODE_FLASH	0x0c

#define AW36516_CHANNELS	2
#define AW36516_LEVELS		30
#define AW36516_TORCH_LEVELS	7
#define AW36516_HW_TIMEOUT_MS	400

/* total LED current of a level in mA */
static const int aw36516_current[AW36516_LEVELS] = {
	22, 90, 158, 226, 294, 362, 430, 498, 566, 634,
	702, 770, 838, 906, 974, 1042, 1110, 1178, 1246, 1314,
	1382, 1450, 1518, 1586, 1654, 1722, 1790, 1858, 1926, 1994,
};

static const u8 aw36516_flash_level[AW36516_LEVELS] = {
	0x02, 0x0a, 0x13, 0x1c, 0x25, 0x2d, 0x36, 0x3f, 0x47, 0x50,
	0x59, 0x61, 0x6a, 0x73, 0x7b, 0x84, 0x8d, 0x95, 0x9e, 0xa7,
	0xb0, 0xb8, 0xc1, 0xca, 0xd2, 0xdb, 0xe4, 0xfc, 0xf5, 0xfe,
};

static const u8 aw36516_torch_level[AW36516_LEVELS] = {
	0x0a, 0x2d, 0x50, 0x72, 0x95, 0xb8, 0xda, 0xfd,
};

struct aw36516_off_work {
	struct delayed_work work;
	int channel;
};

static struct i2c_client *aw36516_client;
static struct pinctrl *aw36516_pinctrl;
static struct pinctrl_state *aw36516_hwen_high;
static struct pinctrl_state *aw36516_hwen_low;

/* protects the use count and the power state */
static DEFINE_MUTEX(aw36516_mutex);
/* protects the enable register and its copy */
static DEFINE_MUTEX(aw36516_reg_mutex);
static int aw36516_use_count;
static u8 aw36516_reg_enable;
static int aw36516_level[AW36516_CHANNELS] = { -1, -1 };
static unsigned int aw36516_timeout_ms[AW36516_CHANNELS] = { 100, 100 };
static struct aw36516_off_work aw36516_off[AW36516_CHANNELS];

static int aw36516_write(u8 reg, u8 val)
{
	int ret = i2c_smbus_write_byte_data(aw36516_client, reg, val);

	if (ret < 0)
		pr_err("failed to write 0x%02x: %d\n", reg, ret);
	return ret;
}

static int aw36516_enable(int channel)
{
	u8 mode = aw36516_level[channel] < AW36516_TORCH_LEVELS ?
		AW36516_MODE_TORCH : AW36516_MODE_FLASH;
	int ret;

	mutex_lock(&aw36516_reg_mutex);
	aw36516_reg_enable |= mode | AW36516_EN_LED(channel);
	ret = aw36516_write(AW36516_REG_ENABLE, aw36516_reg_enable);
	mutex_unlock(&aw36516_reg_mutex);

	return ret;
}

static int aw36516_disable(int channel)
{
	int ret;

	mutex_lock(&aw36516_reg_mutex);
	aw36516_reg_enable &= ~AW36516_EN_LED(channel);
	/* the mode is common to both LEDs, drop it with the last one */
	if (!(aw36516_reg_enable & AW36516_EN_MASK))
		aw36516_reg_enable &= ~AW36516_MODE_FLASH;
	aw36516_level[channel] = -1;
	ret = aw36516_write(AW36516_REG_ENABLE, aw36516_reg_enable);
	mutex_unlock(&aw36516_reg_mutex);

	return ret;
}

static void aw36516_off_func(struct work_struct *work)
{
	struct aw36516_off_work *off =
		container_of(work, struct aw36516_off_work, work.work);

	aw36516_disable(off->channel);
}

static int aw36516_set_level(int channel, int level)
{
	int ret;

	level = clamp(level, 0, AW36516_LEVELS - 1);
	ret = aw36516_write(AW36516_REG_TORCH(channel),
			    aw36516_torch_level[level]);
	if (ret < 0)
		return ret;

	aw36516_level[channel] = level;
	return aw36516_write(AW36516_REG_FLASH(channel),
			     aw36516_flash_level[level]);
}

static int aw36516_operate(int channel, bool enable)
{
	cancel_delayed_work_sync(&aw36516_off[channel].work);
	if (!enable)
		return aw36516_disable(channel);

	if (aw36516_timeout_ms[channel])
		schedule_delayed_work(&aw36516_off[channel].work,
			msecs_to_jiffies(aw36516_timeout_ms[channel]));
	return aw36516_enable(channel);
}

static int aw36516_init(void)
{
	int ret;

	pinctrl_select_state(aw36516_pinctrl, aw36516_hwen_high);
	msleep(20);

	mutex_lock(&aw36516_reg_mutex);
	aw36516_reg_enable = 0;
	ret = aw36516_write(AW36516_REG_ENABLE, 0);
	mutex_unlock(&aw36516_reg_mutex);
	if (ret < 0)
		return ret;

	return aw36516_write(AW36516_REG_TIMING, 0x0f);
}

static void aw36516_uninit(void)
{
	int i;

	for (i = 0; i < AW36516_CHANNELS; i++)
		aw36516_operate(i, false);
	pinctrl_select_state(aw36516_pinctrl, aw36516_hwen_low);
}

static int aw36516_ioctl(unsigned int cmd, unsigned long arg)
{
	struct flashlight_dev_arg *fl_arg = (struct flashlight_dev_arg *)arg;
	int channel = fl_arg->channel;
	int ret;

	if (channel < 0 || channel >= AW36516_CHANNELS)
		return -EINVAL;

	switch (cmd) {
	case FLASH_IOC_SET_TIME_OUT_TIME_MS:
		aw36516_timeout_ms[channel] = fl_arg->arg;
		return 0;
	case FLASH_IOC_SET_DUTY:
		aw36516_set_level(channel, fl_arg->arg);
		return 0;
	case FLASH_IOC_SET_ONOFF:
		aw36516_operate(channel, fl_arg->arg == 1);
		return 0;
	case FLASH_IOC_GET_DUTY_NUMBER:
		fl_arg->arg = AW36516_LEVELS;
		return 0;
	case FLASH_IOC_GET_MAX_TORCH_DUTY:
		fl_arg->arg = AW36516_TORCH_LEVELS - 1;
		return 0;
	case FLASH_IOC_GET_DUTY_CURRENT:
		fl_arg->arg = aw36516_current[clamp(fl_arg->arg, 0,
						    AW36516_LEVELS - 1)];
		return 0;
	case FLASH_IOC_GET_HW_TIMEOUT:
		fl_arg->arg = AW36516_HW_TIMEOUT_MS;
		return 0;
	case FLASH_IOC_GET_HW_FAULT:
	case FLASH_IOC_GET_HW_FAULT2:
		ret = i2c_smbus_read_byte_data(aw36516_client,
				cmd == FLASH_IOC_GET_HW_FAULT ?
				AW36516_REG_FLAG1 : AW36516_REG_FLAG2);
		fl_arg->arg = ret;
		return 0;
	default:
		return -ENOTTY;
	}
}

static int aw36516_open(void)
{
	return 0;
}

static int aw36516_release(void)
{
	return 0;
}

static int aw36516_set_driver(int set)
{
	int ret = 0;

	mutex_lock(&aw36516_mutex);
	if (set) {
		if (!aw36516_use_count)
			ret = aw36516_init();
		aw36516_use_count++;
	} else if (aw36516_use_count > 0 && !--aw36516_use_count) {
		aw36516_uninit();
	}
	mutex_unlock(&aw36516_mutex);

	return ret;
}

static ssize_t aw36516_strobe_store(struct flashlight_arg arg)
{
	if (arg.channel < 0 || arg.channel >= AW36516_CHANNELS)
		return -EINVAL;

	aw36516_set_driver(1);
	aw36516_set_level(arg.channel, arg.level);
	aw36516_timeout_ms[arg.channel] = 0;
	aw36516_operate(arg.channel, arg.level >= 0);
	msleep(arg.dur);
	aw36516_operate(arg.channel, false);
	aw36516_set_driver(0);

	return 0;
}

static struct flashlight_operations aw36516_ops = {
	.flashlight_open = aw36516_open,
	.flashlight_release = aw36516_release,
	.flashlight_ioctl = aw36516_ioctl,
	.flashlight_strobe_store = aw36516_strobe_store,
	.flashlight_set_driver = aw36516_set_driver,
};

static int aw36516_i2c_probe(struct i2c_client *client)
{
	int i;

	if (!i2c_check_functionality(client->adapter,
				     I2C_FUNC_SMBUS_BYTE_DATA))
		return -ENODEV;

	for (i = 0; i < AW36516_CHANNELS; i++) {
		aw36516_off[i].channel = i;
		INIT_DELAYED_WORK(&aw36516_off[i].work, aw36516_off_func);
	}

	aw36516_client = client;
	return flashlight_dev_register(AW36516_NAME, &aw36516_ops);
}

static void aw36516_i2c_remove(struct i2c_client *client)
{
	int i;

	flashlight_dev_unregister(AW36516_NAME);
	for (i = 0; i < AW36516_CHANNELS; i++)
		cancel_delayed_work_sync(&aw36516_off[i].work);
}

static const struct of_device_id aw36516_i2c_of_match[] = {
	{ .compatible = "mediatek,strobe_main" },
	{ }
};

static struct i2c_driver aw36516_i2c_driver = {
	.driver = {
		.name = AW36516_NAME,
		.of_match_table = aw36516_i2c_of_match,
	},
	.probe = aw36516_i2c_probe,
	.remove = aw36516_i2c_remove,
};

/*
 * `mediatek,strobe_main` is the I2C node of every MediaTek rear flash, only
 * the platform node names the chip. Add the I2C driver from there.
 */
static int aw36516_probe(struct platform_device *pdev)
{
	aw36516_pinctrl = devm_pinctrl_get(&pdev->dev);
	if (IS_ERR(aw36516_pinctrl))
		return PTR_ERR(aw36516_pinctrl);

	aw36516_hwen_high = pinctrl_lookup_state(aw36516_pinctrl,
						 "aw36516hwen_high");
	if (IS_ERR(aw36516_hwen_high))
		return PTR_ERR(aw36516_hwen_high);

	aw36516_hwen_low = pinctrl_lookup_state(aw36516_pinctrl,
						"aw36516hwen_low");
	if (IS_ERR(aw36516_hwen_low))
		return PTR_ERR(aw36516_hwen_low);

	return i2c_add_driver(&aw36516_i2c_driver);
}

static void aw36516_remove(struct platform_device *pdev)
{
	i2c_del_driver(&aw36516_i2c_driver);
}

static const struct of_device_id aw36516_of_match[] = {
	{ .compatible = "mediatek,flashlights_aw36516" },
	{ }
};
MODULE_DEVICE_TABLE(of, aw36516_of_match);

static struct platform_driver aw36516_platform_driver = {
	.probe = aw36516_probe,
	.remove = aw36516_remove,
	.driver = {
		.name = AW36516_NAME,
		.of_match_table = aw36516_of_match,
	},
};

static int __init flashlight_aw36516_init(void)
{
	return platform_driver_register(&aw36516_platform_driver);
}
late_initcall(flashlight_aw36516_init);

static void __exit flashlight_aw36516_exit(void)
{
	platform_driver_unregister(&aw36516_platform_driver);
}
module_exit(flashlight_aw36516_exit);

MODULE_DESCRIPTION("Awinic AW36516 flashlight driver");
MODULE_LICENSE("GPL");
