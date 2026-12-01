// SPDX-License-Identifier: GPL-2.0
/*
 * tablareg: Lumia 925 audio bring-up. Read/write WCD9310 (Tabla) codec registers over SLIMbus
 * value elements (register r = element 0x800 + r), like downstream wcd9xxx. Binds to the Tabla
 * device 217:60:<dev_idx>:0 (default 1 = PGD/"slim" device that downstream uses for codec registers).
 *
 * debugfs /sys/kernel/debug/tablareg, write one or more lines (all numbers hex, 0x optional):
 *   w REG VAL          write
 *   u REG MASK VAL     read-modify-write
 *   r REG [COUNT]      read (output collected, read back by cat)
 *   d USEC             delay
 *   R/W/U ...          same on the interface device 217:60:0:0 (SLIMbus slave port regs)
 *   # ...              comment
 * cat returns (and clears) the collected output. Errors are reported there and in dmesg.
 * Debug only.
 */
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/slimbus.h>
#include <linux/uaccess.h>

#define TABLA_REG_OFFSET	0x800
#define OUTBUF_SZ		16384

static int dev_idx = 1;
module_param(dev_idx, int, 0444);

static struct slim_device *tdev, *idev, *cur;
static struct dentry *dent;
static DEFINE_MUTEX(lock);
static char *outbuf;
static size_t outlen;

static __printf(1, 2) void out(const char *fmt, ...)
{
	va_list ap;

	if (outlen >= OUTBUF_SZ - 1)
		return;
	va_start(ap, fmt);
	outlen += vscnprintf(outbuf + outlen, OUTBUF_SZ - outlen, fmt, ap);
	va_end(ap);
}

static int rd(u32 reg)
{
	return slim_readb(cur, TABLA_REG_OFFSET + reg);
}

static int wr(u32 reg, u8 val)
{
	return slim_writeb(cur, TABLA_REG_OFFSET + reg, val);
}

static void do_line(char *line)
{
	u32 a[3];
	char op;
	int n, ret, i;

	line = strim(line);
	if (!*line || *line == '#')
		return;
	op = *line;
	cur = tdev;
	if (op == 'R' || op == 'W' || op == 'U') {
		if (!idev) {
			out("ERR no interface device\n");
			return;
		}
		cur = idev;
		op += 'a' - 'A';
	}
	n = sscanf(line + 1, "%x %x %x", &a[0], &a[1], &a[2]);
	switch (op) {
	case 'w':
		if (n != 2)
			goto bad;
		ret = wr(a[0], a[1]);
		if (ret)
			out("ERR w %03x %02x -> %d\n", a[0], a[1], ret);
		break;
	case 'u':
		if (n != 3)
			goto bad;
		ret = rd(a[0]);
		if (ret < 0) {
			out("ERR u %03x read -> %d\n", a[0], ret);
			break;
		}
		ret = wr(a[0], (ret & ~a[1]) | (a[2] & a[1]));
		if (ret)
			out("ERR u %03x write -> %d\n", a[0], ret);
		break;
	case 'r':
		if (n < 1)
			goto bad;
		if (n < 2)
			a[1] = 1;
		for (i = 0; i < a[1]; i++) {
			if (i % 16 == 0)
				out("%s%03x:", i ? "\n" : "", a[0] + i);
			ret = rd(a[0] + i);
			if (ret < 0)
				out(" E%d", ret);
			else
				out(" %02x", ret);
		}
		out("\n");
		break;
	case 'd':
		if (n != 1)
			goto bad;
		fsleep(a[0]);
		break;
	default:
		goto bad;
	}
	return;
bad:
	out("ERR bad line: %s\n", line);
}

static ssize_t tr_write(struct file *f, const char __user *ubuf, size_t len, loff_t *ppos)
{
	char *buf, *p, *line;

	if (len > 65536)
		return -E2BIG;
	buf = memdup_user_nul(ubuf, len);
	if (IS_ERR(buf))
		return PTR_ERR(buf);
	mutex_lock(&lock);
	p = buf;
	while ((line = strsep(&p, "\n;")))
		do_line(line);
	mutex_unlock(&lock);
	kfree(buf);
	return len;
}

static ssize_t tr_read(struct file *f, char __user *ubuf, size_t len, loff_t *ppos)
{
	ssize_t ret;

	mutex_lock(&lock);
	ret = simple_read_from_buffer(ubuf, len, ppos, outbuf, outlen);
	if (*ppos >= outlen) {
		outlen = 0;
		*ppos = 0;
		if (ret == 0)
			ret = 0;
	}
	mutex_unlock(&lock);
	return ret;
}

static const struct file_operations tr_fops = {
	.owner = THIS_MODULE,
	.read = tr_read,
	.write = tr_write,
	.llseek = noop_llseek,
};

static int tablareg_probe(struct slim_device *sdev)
{
	int ret;

	ret = slim_get_logical_addr(sdev);
	if (sdev->e_addr.dev_index != dev_idx) {
		dev_info(&sdev->dev, "tablareg: interface dev laddr ret %d la 0x%x\n", ret, sdev->laddr);
		if (!ret)
			idev = sdev;
		return 0;
	}
	dev_info(&sdev->dev, "tablareg: laddr ret %d la 0x%x\n", ret, sdev->laddr);
	if (ret)
		return ret;
	tdev = sdev;
	dent = debugfs_create_file("tablareg", 0600, NULL, NULL, &tr_fops);
	return 0;
}

static void tablareg_remove(struct slim_device *sdev)
{
	if (sdev == idev)
		idev = NULL;
	if (sdev == tdev) {
		debugfs_remove(dent);
		tdev = NULL;
	}
}

static const struct slim_device_id tablareg_id[] = {
	{ 0x217, 0x60, 0x0, 0x0 },
	{ 0x217, 0x60, 0x1, 0x0 },
	{ }
};
MODULE_DEVICE_TABLE(slim, tablareg_id);

static struct slim_driver tablareg_driver = {
	.driver.name = "tablareg",
	.probe = tablareg_probe,
	.remove = tablareg_remove,
	.id_table = tablareg_id,
};

static int __init tablareg_init(void)
{
	outbuf = kzalloc(OUTBUF_SZ, GFP_KERNEL);
	if (!outbuf)
		return -ENOMEM;
	return slim_driver_register(&tablareg_driver);
}

static void __exit tablareg_exit(void)
{
	slim_driver_unregister(&tablareg_driver);
	kfree(outbuf);
}

module_init(tablareg_init);
module_exit(tablareg_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925 debug: WCD9310 register access over SLIMbus");
