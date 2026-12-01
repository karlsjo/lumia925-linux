// SPDX-License-Identifier: GPL-2.0
/*
 * lumia-bms: read the PM8921 BMS coulomb counter and VSENSE_AVG (battery current) on the
 * Lumia 925. Debug helper for power measurements; register sequence from the msm-3.0
 * pm8921-bms.c (Code Aurora, GPL-2.0). Only touches BMS_CONTROL/BMS_OUTPUT0/1.
 *   cat /sys/kernel/debug/lumia-bms    ->  "cc <raw s32> vsense <raw s16> ctl 0x..\n"
 * Conversion (PMIC rev >= 2.0, done in userspace): CC 86.8056 uV/bit per 55/32768 s tick,
 * VSENSE 5.42535 uV/bit; I = V / R_sense.
 */
#include <linux/debugfs.h>
#include <linux/device.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

#define BMS_CONTROL	0x224
#define BMS_OUTPUT0	0x230
#define BMS_OUTPUT1	0x231
#define HOLD_OREG_DATA	BIT(1)
#define SELECT_MASK	0x1c
#define SEL_CC_MSB	3
#define SEL_CC_LSB	4
#define SEL_VSENSE_AVG	6

static struct dentry *dent;
static struct regmap *map;
static DEFINE_MUTEX(lock);

static int read_output(unsigned int sel, u16 *out)
{
	unsigned int lo, hi;
	int ret;

	ret = regmap_update_bits(map, BMS_CONTROL, SELECT_MASK, sel << 2);
	if (!ret)
		ret = regmap_read(map, BMS_OUTPUT0, &lo);
	if (!ret)
		ret = regmap_read(map, BMS_OUTPUT1, &hi);
	*out = lo | hi << 8;
	return ret;
}

static int bms_show(struct seq_file *s, void *unused)
{
	unsigned int ctl;
	u16 lsw = 0, msw = 0, vs = 0;
	int ret;

	mutex_lock(&lock);
	ret = regmap_read(map, BMS_CONTROL, &ctl);
	if (!ret)
		ret = regmap_update_bits(map, BMS_CONTROL, HOLD_OREG_DATA, HOLD_OREG_DATA);
	if (!ret)
		ret = read_output(SEL_CC_LSB, &lsw);
	if (!ret)
		ret = read_output(SEL_CC_MSB, &msw);
	if (!ret)
		ret = read_output(SEL_VSENSE_AVG, &vs);
	/* restore original select bits and release the hold */
	regmap_write(map, BMS_CONTROL, ctl & ~HOLD_OREG_DATA);
	mutex_unlock(&lock);
	if (ret)
		return ret;
	seq_printf(s, "cc %d vsense %d ctl 0x%02x\n", (s32)((u32)msw << 16 | lsw), (s16)vs, ctl);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(bms);

/* lumia-pmread: echo "0x0ae 0x40" > lumia-pmread; cat lumia-pmread  (reads only those registers) */
static unsigned int rd_base, rd_count = 1;
static struct dentry *rdent;

static int pmread_show(struct seq_file *s, void *unused)
{
	unsigned int i, v;

	for (i = 0; i < rd_count; i++) {
		if (regmap_read(map, rd_base + i, &v))
			seq_printf(s, "%03x: err\n", rd_base + i);
		else
			seq_printf(s, "%03x: %02x\n", rd_base + i, v);
	}
	return 0;
}

static int pmread_open(struct inode *inode, struct file *file)
{
	return single_open(file, pmread_show, NULL);
}

static ssize_t pmread_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	char buf[32];
	unsigned int b, c = 1;

	if (len >= sizeof(buf) || copy_from_user(buf, ubuf, len))
		return -EINVAL;
	buf[len] = 0;
	if (sscanf(buf, "%i %i", &b, &c) < 1 || b > 0x3ff || !c || b + c > 0x400)
		return -EINVAL;
	rd_base = b;
	rd_count = c;
	return len;
}

static const struct file_operations pmread_fops = {
	.owner = THIS_MODULE, .open = pmread_open, .read = seq_read, .llseek = seq_lseek,
	.release = single_release, .write = pmread_write,
};

static int __init lumia_bms_init(void)
{
	struct device *dev = bus_find_device_by_name(&platform_bus_type, NULL, "500000.ssbi:pmic");

	if (!dev)
		return -ENODEV;
	map = dev_get_regmap(dev, NULL);
	put_device(dev);
	if (!map)
		return -ENODEV;
	dent = debugfs_create_file("lumia-bms", 0400, NULL, NULL, &bms_fops);
	rdent = debugfs_create_file("lumia-pmread", 0600, NULL, NULL, &pmread_fops);
	return 0;
}

static void __exit lumia_bms_exit(void)
{
	debugfs_remove(rdent);
	debugfs_remove(dent);
}

module_init(lumia_bms_init);
module_exit(lumia_bms_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925: PM8921 BMS coulomb counter / battery current readout");
