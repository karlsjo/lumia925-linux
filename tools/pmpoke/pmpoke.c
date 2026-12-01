// SPDX-License-Identifier: GPL-2.0
/*
 * pmpoke: debug helper for the Lumia 925 port. Writes single PM8921 registers through the PMIC's
 * regmap (the regmap debugfs is read-only). Used to find which PMIC MPP drives the Start key LED.
 *   echo "0x55 0xa5" > /sys/kernel/debug/pmpoke      (register value)
 * Reading back: /sys/kernel/debug/regmap/500000.ssbi:pmic/registers
 * Debug only: not for normal use, writes whatever it is told to.
 */
#include <linux/debugfs.h>
#include <linux/device.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/uaccess.h>

static struct dentry *dent;
static struct regmap *map;

static ssize_t pmpoke_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	char buf[32];
	unsigned int reg, val;
	int ret;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = 0;
	if (sscanf(buf, "%i %i", &reg, &val) != 2 || reg > 0x3ff || val > 0xff)
		return -EINVAL;
	ret = regmap_write(map, reg, val);
	pr_info("pmpoke: 0x%03x <- 0x%02x (%d)\n", reg, val, ret);
	return ret ? ret : len;
}

static const struct file_operations pmpoke_fops = {
	.owner = THIS_MODULE,
	.write = pmpoke_write,
};

static int __init pmpoke_init(void)
{
	struct device *dev = bus_find_device_by_name(&platform_bus_type, NULL, "500000.ssbi:pmic");

	if (!dev)
		return -ENODEV;
	map = dev_get_regmap(dev, NULL);
	put_device(dev);
	if (!map)
		return -ENODEV;
	dent = debugfs_create_file("pmpoke", 0200, NULL, NULL, &pmpoke_fops);
	return 0;
}

static void __exit pmpoke_exit(void)
{
	debugfs_remove(dent);
}

module_init(pmpoke_init);
module_exit(pmpoke_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925 debug: write PM8921 registers");
