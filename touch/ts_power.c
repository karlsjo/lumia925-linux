// SPDX-License-Identifier: GPL-2.0
/*
 * Debug helper for the Lumia 925 touch controller: powers the chip at i2c 0-004b the way the
 * Windows ACPI PEP does for \_SB.TCH1 D0 (L9 + LVS4 on, reset GPIO 50 released, 150 ms delay),
 * so it can be probed from userspace with i2c-tools while no touch driver is bound.
 * Uses the supplies/reset-gpios of the DT node touchscreen@4b. rmmod powers it off again.
 */
#include <linux/module.h>
#include <linux/i2c.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/regulator/consumer.h>

static struct device *dev;
static struct regulator *vdd, *vdda;
static struct gpio_desc *rst;

static int __init ts_power_init(void)
{
	int ret;

	dev = bus_find_device_by_name(&i2c_bus_type, NULL, "0-004b");
	if (!dev)
		return -ENODEV;
	if (dev->driver) {
		dev_err(dev, "a driver is bound, unbind it first\n");
		ret = -EBUSY;
		goto put_dev;
	}
	vdd = regulator_get(dev, "vdd");
	vdda = regulator_get(dev, "vdda");
	if (IS_ERR(vdd) || IS_ERR(vdda)) {
		ret = -EPROBE_DEFER;
		goto put_reg;
	}
	/* asserted (line low) while the rails come up */
	rst = gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(rst)) {
		ret = PTR_ERR(rst);
		goto put_reg;
	}
	ret = regulator_enable(vdd);
	if (ret)
		goto put_gpio;
	ret = regulator_enable(vdda);
	if (ret)
		goto off_vdd;
	msleep(10);
	gpiod_set_value_cansleep(rst, 0);
	msleep(150);
	dev_info(dev, "powered: vdd=%d uV vdda=%d uV, reset released\n",
		 regulator_get_voltage(vdd), regulator_get_voltage(vdda));
	return 0;

off_vdd:
	regulator_disable(vdd);
put_gpio:
	gpiod_put(rst);
put_reg:
	if (!IS_ERR_OR_NULL(vdda))
		regulator_put(vdda);
	if (!IS_ERR_OR_NULL(vdd))
		regulator_put(vdd);
put_dev:
	put_device(dev);
	return ret;
}

static void __exit ts_power_exit(void)
{
	gpiod_set_value_cansleep(rst, 1);
	regulator_disable(vdda);
	regulator_disable(vdd);
	gpiod_put(rst);
	regulator_put(vdda);
	regulator_put(vdd);
	put_device(dev);
}

module_init(ts_power_init);
module_exit(ts_power_exit);
MODULE_DESCRIPTION("Lumia 925 touch power-on helper (debug)");
MODULE_LICENSE("GPL");
