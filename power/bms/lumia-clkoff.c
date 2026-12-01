// SPDX-License-Identifier: GPL-2.0
/*
 * lumia-clkoff: switch off single GCC clocks that UEFI left running and that no Linux driver owns
 * (they stay on because the kernel boots with clk_ignore_unused), to measure what each one costs.
 *
 *   echo "off sdc3_clk" > /sys/kernel/debug/lumia-clkoff   enable+disable once -> count 0 -> HW off
 *   echo "on sdc3_clk"  > /sys/kernel/debug/lumia-clkoff   enable and keep it on (until rmmod)
 *   cat /sys/kernel/debug/lumia-clkoff                     list of known clocks and their state
 *
 * Only clocks from the table below can be named: CPU PLLs, PMIC arbiter, XO and RPM clocks are left
 * out on purpose (switching those off kills the phone). Indices: dt-bindings qcom,gcc-msm8960.h.
 */
#include <linux/module.h>
#include <linux/debugfs.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/of.h>
#include <linux/uaccess.h>

static const struct { const char *name; int idx; } clks[] = {
	{ "sdc3_clk", 122 }, { "usb_fs2_h_clk", 142 }, { "usb_fs2_xcvr_fs_clk", 144 },
	{ "usb_fs2_system_clk", 145 }, { "gsbi5_h_clk", 151 }, { "gsbi10_h_clk", 156 },
	{ "gsbi5_uart_clk", 168 }, { "gsbi10_qup_clk", 202 }, { "ce1_core_clk", 92 },
	{ "adm0_clk", 38 }, { "adm0_pbus_clk", 39 }, { "prng_clk", 264 },
};
static struct clk *held[ARRAY_SIZE(clks)];	/* clocks switched back on with "on" */
static struct device_node *gcc;
static struct dentry *dent;

static struct clk *get_clk(int idx)
{
	struct of_phandle_args a = { .np = gcc, .args_count = 1, .args = { idx } };
	return of_clk_get_from_provider(&a);
}

static ssize_t clkoff_write(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	char buf[64], cmd[8], name[48];
	struct clk *c;
	int i, ret;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = 0;
	if (sscanf(buf, "%7s %47s", cmd, name) != 2)
		return -EINVAL;
	for (i = 0; i < ARRAY_SIZE(clks); i++)
		if (!strcmp(name, clks[i].name))
			break;
	if (i == ARRAY_SIZE(clks))
		return -ENOENT;

	if (!strcmp(cmd, "off")) {
		if (held[i]) {
			clk_disable_unprepare(held[i]);
			clk_put(held[i]);
			held[i] = NULL;
		}
		c = get_clk(clks[i].idx);
		if (IS_ERR(c))
			return PTR_ERR(c);
		ret = clk_prepare_enable(c);	/* count 0 -> 1 ... */
		if (!ret)
			clk_disable_unprepare(c);	/* ... -> 0: the framework now gates the hardware */
		pr_info("lumia-clkoff: %s off (%d), hw enabled now %d\n", name, ret, __clk_is_enabled(c));
		clk_put(c);
		return ret ? ret : len;
	}
	if (!strcmp(cmd, "on")) {
		if (held[i])
			return len;
		c = get_clk(clks[i].idx);
		if (IS_ERR(c))
			return PTR_ERR(c);
		ret = clk_prepare_enable(c);
		if (ret) {
			clk_put(c);
			return ret;
		}
		held[i] = c;
		pr_info("lumia-clkoff: %s on\n", name);
		return len;
	}
	return -EINVAL;
}

static int clkoff_show(struct seq_file *s, void *v)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(clks); i++) {
		struct clk *c = get_clk(clks[i].idx);

		if (IS_ERR(c)) {
			seq_printf(s, "%-22s error %ld\n", clks[i].name, PTR_ERR(c));
			continue;
		}
		seq_printf(s, "%-22s hw=%d rate=%lu%s\n", clks[i].name, __clk_is_enabled(c),
			   clk_get_rate(c), held[i] ? " (held on)" : "");
		clk_put(c);
	}
	return 0;
}

static int clkoff_open(struct inode *inode, struct file *file)
{
	return single_open(file, clkoff_show, NULL);
}

static const struct file_operations clkoff_fops = {
	.owner = THIS_MODULE, .open = clkoff_open, .read = seq_read, .llseek = seq_lseek,
	.release = single_release, .write = clkoff_write,
};

static int __init clkoff_init(void)
{
	gcc = of_find_compatible_node(NULL, NULL, "qcom,gcc-msm8960");
	if (!gcc)
		return -ENODEV;
	dent = debugfs_create_file("lumia-clkoff", 0600, NULL, NULL, &clkoff_fops);
	return 0;
}

static void __exit clkoff_exit(void)
{
	int i;

	debugfs_remove(dent);
	for (i = 0; i < ARRAY_SIZE(clks); i++)
		if (held[i]) {
			clk_disable_unprepare(held[i]);
			clk_put(held[i]);
		}
	of_node_put(gcc);
}

module_init(clkoff_init);
module_exit(clkoff_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925: switch off unused GCC clocks one by one for power measurements");
