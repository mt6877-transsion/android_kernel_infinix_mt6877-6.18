// SPDX-License-Identifier: GPL-2.0-only
/*
 * USB data line switch of the Infinix X6815 and X6815B
 *
 * An external switch connects D+ and D- of the USB port either to the USB
 * controller or to an I2C bus for the protocol of the vendor's charger. That
 * protocol is not supported, so keep the switch on the USB controller, where
 * the bootloader may not have left it.
 *
 * On the X6815C and X6815D the charge pump drives the lines itself. Their
 * node has `switch_built_in_ic` and nothing is to be done.
 */

#include <linux/err.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/property.h>

static int tran_usb_switch_probe(struct platform_device *pdev)
{
	static const char * const names[] = {
		"dv2_usb_switch_gpio_low1",
		"dv2_usb_switch_gpio_low2",
	};
	struct device *dev = &pdev->dev;
	struct pinctrl_state *state;
	struct pinctrl *pinctrl;
	int i, ret;

	if (device_property_read_bool(dev, "switch_built_in_ic"))
		return 0;

	pinctrl = devm_pinctrl_get(dev);
	if (IS_ERR(pinctrl))
		return dev_err_probe(dev, PTR_ERR(pinctrl), "no pinctrl\n");

	for (i = 0; i < ARRAY_SIZE(names); i++) {
		state = pinctrl_lookup_state(pinctrl, names[i]);
		if (IS_ERR(state))
			return dev_err_probe(dev, PTR_ERR(state),
					     "no state %s\n", names[i]);
		ret = pinctrl_select_state(pinctrl, state);
		if (ret)
			return dev_err_probe(dev, ret, "failed to select %s\n",
					     names[i]);
	}

	return 0;
}

static const struct of_device_id tran_usb_switch_of_match[] = {
	{ .compatible = "tran,usb_switch" },
	{ }
};
MODULE_DEVICE_TABLE(of, tran_usb_switch_of_match);

static struct platform_driver tran_usb_switch_driver = {
	.probe = tran_usb_switch_probe,
	.driver = {
		.name = "tran_usb_switch",
		.of_match_table = tran_usb_switch_of_match,
	},
};
module_platform_driver(tran_usb_switch_driver);

MODULE_DESCRIPTION("USB data line switch of the Infinix X6815 and X6815B");
MODULE_LICENSE("GPL");
