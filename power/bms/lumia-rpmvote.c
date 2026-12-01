// SPDX-License-Identifier: GPL-2.0
/*
 * lumia-rpmvote: experiment with the apps processor's RPM bus/DDR clock votes on the Lumia 925.
 * Background: clk-rpm's handoff votes INT_MAX (= maximum) for every fabric, EBI1 (DDR) and QDSS
 * in both active and sleep sets; normally clk_disable_unused() drops them, but this port boots
 * with clk_ignore_unused, so they stay at maximum forever.
 * This module takes a reference on each RPM clock (keeps the current max vote) and lets you set
 * a rate:  echo "ebi1 266000000" > /sys/kernel/debug/lumia-rpmvote ; cat it to see the rates.
 * Rate 0 = no vote from apps. Unloading restores INT_MAX before releasing the clocks.
 */
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/debugfs.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

static const struct { const char *name; int idx; } rpm_clks[] = {
	{ "afab", 4 }, { "cfpb", 6 }, { "qdss", 8 }, { "daytona", 10 }, { "ebi1", 12 },
	{ "mmfab", 14 }, { "mmfpb", 16 }, { "sfab", 18 }, { "sfpb", 20 },
};
#define N ARRAY_SIZE(rpm_clks)
static struct clk *clks[N];
static struct dentry *dent;

static int show(struct seq_file *s, void *unused)
{
	int i;

	for (i = 0; i < N; i++)
		if (clks[i])
			seq_printf(s, "%-8s %lu\n", rpm_clks[i].name, clk_get_rate(clks[i]));
	return 0;
}

static int open_fn(struct inode *inode, struct file *file)
{
	return single_open(file, show, NULL);
}

static ssize_t write_fn(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	char buf[48], name[16];
	unsigned long rate;
	int i, ret;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = 0;
	if (sscanf(buf, "%15s %lu", name, &rate) != 2)
		return -EINVAL;
	for (i = 0; i < N; i++) {
		if (clks[i] && !strcmp(name, rpm_clks[i].name)) {
			ret = clk_set_rate(clks[i], rate);
			pr_info("lumia-rpmvote: %s -> %lu: %d\n", name, rate, ret);
			return ret ? ret : len;
		}
	}
	return -ENOENT;
}

static const struct file_operations fops = {
	.owner = THIS_MODULE, .open = open_fn, .read = seq_read, .llseek = seq_lseek,
	.release = single_release, .write = write_fn,
};

static int __init rpmvote_init(void)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, "qcom,rpmcc");
	struct of_phandle_args args = { .np = np, .args_count = 1 };
	int i, ret;

	if (!np)
		return -ENODEV;
	for (i = 0; i < N; i++) {
		args.args[0] = rpm_clks[i].idx;
		clks[i] = of_clk_get_from_provider(&args);
		if (IS_ERR(clks[i])) {
			pr_warn("lumia-rpmvote: %s: %ld\n", rpm_clks[i].name, PTR_ERR(clks[i]));
			clks[i] = NULL;
			continue;
		}
		ret = clk_prepare_enable(clks[i]);   /* votes the current rate (INT_MAX) again */
		if (ret) {
			clk_put(clks[i]);
			clks[i] = NULL;
		}
	}
	of_node_put(np);
	dent = debugfs_create_file("lumia-rpmvote", 0600, NULL, NULL, &fops);
	return 0;
}

static void __exit rpmvote_exit(void)
{
	int i;

	debugfs_remove(dent);
	for (i = 0; i < N; i++) {
		if (!clks[i])
			continue;
		clk_set_rate(clks[i], INT_MAX);
		/* keep the prepare/enable reference: dropping it would vote 0 */
		clk_put(clks[i]);
	}
}

module_init(rpmvote_init);
module_exit(rpmvote_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925: set RPM fabric/DDR clock votes (power experiments)");
