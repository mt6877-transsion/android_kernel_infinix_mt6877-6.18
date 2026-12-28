// SPDX-License-Identifier: GPL-2.0
/*
 * Orient-Chip OCP81375 flash driver, used as the front flash of the Infinix
 * X6815 and X6815B.
 */

#define pr_fmt(fmt) "flashlights-ocp81375-sub: " fmt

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

#define OCP81375_NAME		"flash-ocp81375"

#define OCP81375_REG_ENABLE	0x01
#define OCP81375_REG_FLASH_LED1	0x03
#define OCP81375_REG_FLASH_LED2	0x04
#define OCP81375_REG_TORCH_LED1	0x05
#define OCP81375_REG_TORCH_LED2	0x06
#define OCP81375_REG_BOOST	0x07
#define OCP81375_REG_TIMING	0x08
#define OCP81375_REG_FLAG1	0x0a
#define OCP81375_REG_FLAG2	0x0b

/* LED1 only: bit 0, plus the mode in bits 2 and 3 */
#define OCP81375_ENABLE_TORCH	0x09
#define OCP81375_ENABLE_FLASH	0x0d

/* The front flash has one LED, on the first output of the chip. */
#define OCP81375_LEVELS		2

struct ocp81375_level {
	int current_ma;
	u8 code;
	bool flash;
};

/* torch: code * 1.95 mA + 1.95 mA, flash: code * 15.63 mA + 15.63 mA */
static const struct ocp81375_level ocp81375_levels[OCP81375_LEVELS] = {
	{ 255, 0x40, false },
	{ 850, 0x35, true },
};

static struct i2c_client *ocp81375_client;
static struct pinctrl *ocp81375_pinctrl;
static struct pinctrl_state *ocp81375_hwen_high;
static struct pinctrl_state *ocp81375_hwen_low;

/* protects the use count and the power state */
static DEFINE_MUTEX(ocp81375_mutex);
static int ocp81375_use_count;
static bool ocp81375_flash_mode;
static unsigned int ocp81375_timeout_ms = 100;

static int ocp81375_write(u8 reg, u8 val)
{
	int ret = i2c_smbus_write_byte_data(ocp81375_client, reg, val);

	if (ret < 0)
		pr_err("failed to write 0x%02x: %d\n", reg, ret);
	return ret;
}

static void ocp81375_off_func(struct work_struct *work)
{
	ocp81375_write(OCP81375_REG_ENABLE, 0);
}
static DECLARE_DELAYED_WORK(ocp81375_off_work, ocp81375_off_func);

static void ocp81375_set_level(int level)
{
	const struct ocp81375_level *l =
		&ocp81375_levels[clamp(level, 0, OCP81375_LEVELS - 1)];

	ocp81375_flash_mode = l->flash;
	if (l->flash) {
		ocp81375_write(OCP81375_REG_FLASH_LED1, l->code);
		ocp81375_write(OCP81375_REG_FLASH_LED2, 0);
	} else {
		ocp81375_write(OCP81375_REG_TORCH_LED1, l->code);
		ocp81375_write(OCP81375_REG_TORCH_LED2, 0);
	}
	usleep_range(3000, 3500);
}

static void ocp81375_operate(bool enable)
{
	cancel_delayed_work_sync(&ocp81375_off_work);
	if (!enable) {
		ocp81375_write(OCP81375_REG_ENABLE, 0);
		return;
	}

	if (ocp81375_timeout_ms)
		schedule_delayed_work(&ocp81375_off_work,
				      msecs_to_jiffies(ocp81375_timeout_ms));
	ocp81375_write(OCP81375_REG_ENABLE, ocp81375_flash_mode ?
		       OCP81375_ENABLE_FLASH : OCP81375_ENABLE_TORCH);
}

static int ocp81375_ioctl(unsigned int cmd, unsigned long arg)
{
	struct flashlight_dev_arg *fl_arg = (struct flashlight_dev_arg *)arg;

	switch (cmd) {
	case FLASH_IOC_SET_TIME_OUT_TIME_MS:
		ocp81375_timeout_ms = fl_arg->arg;
		return 0;
	case FLASH_IOC_SET_DUTY:
		ocp81375_set_level(fl_arg->arg);
		return 0;
	case FLASH_IOC_SET_SCENARIO:
		/* the chip has no other LED to couple with */
		return 0;
	case FLASH_IOC_SET_ONOFF:
		ocp81375_operate(fl_arg->arg);
		return 0;
	case FLASH_IOC_GET_DUTY_NUMBER:
		fl_arg->arg = OCP81375_LEVELS;
		return 0;
	case FLASH_IOC_GET_DUTY_CURRENT:
		fl_arg->arg = ocp81375_levels[clamp(fl_arg->arg, 0,
					OCP81375_LEVELS - 1)].current_ma;
		return 0;
	case FLASH_IOC_GET_HW_FAULT:
		fl_arg->arg = i2c_smbus_read_byte_data(ocp81375_client,
						       OCP81375_REG_FLAG1);
		return 0;
	case FLASH_IOC_GET_HW_FAULT2:
		fl_arg->arg = i2c_smbus_read_byte_data(ocp81375_client,
						       OCP81375_REG_FLAG2);
		return 0;
	default:
		return -ENOTTY;
	}
}

static int ocp81375_open(void)
{
	return 0;
}

static int ocp81375_release(void)
{
	return 0;
}

static int ocp81375_set_driver(int set)
{
	mutex_lock(&ocp81375_mutex);
	if (set) {
		if (!ocp81375_use_count++) {
			pinctrl_select_state(ocp81375_pinctrl,
					     ocp81375_hwen_high);
			usleep_range(3000, 3500);
			ocp81375_write(OCP81375_REG_ENABLE, 0x00);
			ocp81375_write(OCP81375_REG_BOOST, 0x09);
			ocp81375_write(OCP81375_REG_TIMING, 0x1f);
		}
	} else if (ocp81375_use_count > 0 && !--ocp81375_use_count) {
		ocp81375_operate(false);
		pinctrl_select_state(ocp81375_pinctrl, ocp81375_hwen_low);
	}
	mutex_unlock(&ocp81375_mutex);

	return 0;
}

static ssize_t ocp81375_strobe_store(struct flashlight_arg arg)
{
	ocp81375_set_driver(1);
	ocp81375_set_level(arg.level);
	ocp81375_timeout_ms = 0;
	ocp81375_operate(arg.level >= 0);
	msleep(arg.dur);
	ocp81375_operate(false);
	ocp81375_set_driver(0);

	return 0;
}

static struct flashlight_operations ocp81375_ops = {
	.flashlight_open = ocp81375_open,
	.flashlight_release = ocp81375_release,
	.flashlight_ioctl = ocp81375_ioctl,
	.flashlight_strobe_store = ocp81375_strobe_store,
	.flashlight_set_driver = ocp81375_set_driver,
};

static int ocp81375_i2c_probe(struct i2c_client *client)
{
	if (!i2c_check_functionality(client->adapter,
				     I2C_FUNC_SMBUS_BYTE_DATA))
		return -ENODEV;

	ocp81375_client = client;
	return flashlight_dev_register(OCP81375_NAME, &ocp81375_ops);
}

static void ocp81375_i2c_remove(struct i2c_client *client)
{
	flashlight_dev_unregister(OCP81375_NAME);
	cancel_delayed_work_sync(&ocp81375_off_work);
}

static const struct of_device_id ocp81375_i2c_of_match[] = {
	{ .compatible = "mediatek,strobe_sub" },
	{ }
};

static struct i2c_driver ocp81375_i2c_driver = {
	.driver = {
		.name = "flashlights-ocp81375-sub",
		.of_match_table = ocp81375_i2c_of_match,
	},
	.probe = ocp81375_i2c_probe,
	.remove = ocp81375_i2c_remove,
};

/*
 * `mediatek,strobe_sub` does not name the chip, only the platform node does.
 * Add the I2C driver from there.
 */
static int ocp81375_probe(struct platform_device *pdev)
{
	ocp81375_pinctrl = devm_pinctrl_get(&pdev->dev);
	if (IS_ERR(ocp81375_pinctrl))
		return PTR_ERR(ocp81375_pinctrl);

	ocp81375_hwen_high = pinctrl_lookup_state(ocp81375_pinctrl,
						  "ocp81375_subhwen_high");
	if (IS_ERR(ocp81375_hwen_high))
		return PTR_ERR(ocp81375_hwen_high);

	ocp81375_hwen_low = pinctrl_lookup_state(ocp81375_pinctrl,
						 "ocp81375_subhwen_low");
	if (IS_ERR(ocp81375_hwen_low))
		return PTR_ERR(ocp81375_hwen_low);

	return i2c_add_driver(&ocp81375_i2c_driver);
}

static void ocp81375_remove(struct platform_device *pdev)
{
	i2c_del_driver(&ocp81375_i2c_driver);
}

static const struct of_device_id ocp81375_of_match[] = {
	{ .compatible = "mediatek,flashlights_ocp81375_sub" },
	{ }
};
MODULE_DEVICE_TABLE(of, ocp81375_of_match);

static struct platform_driver ocp81375_platform_driver = {
	.probe = ocp81375_probe,
	.remove = ocp81375_remove,
	.driver = {
		.name = "flashlights-ocp81375-sub",
		.of_match_table = ocp81375_of_match,
	},
};

static int __init flashlight_ocp81375_init(void)
{
	return platform_driver_register(&ocp81375_platform_driver);
}
late_initcall(flashlight_ocp81375_init);

static void __exit flashlight_ocp81375_exit(void)
{
	platform_driver_unregister(&ocp81375_platform_driver);
}
module_exit(flashlight_ocp81375_exit);

MODULE_DESCRIPTION("Orient-Chip OCP81375 front flashlight driver");
MODULE_LICENSE("GPL");
