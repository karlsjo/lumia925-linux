// SPDX-License-Identifier: GPL-2.0
/*
 * clkon: Lumia 925 debug helper. Enables clocks of a DT clock provider by index and keeps them on
 * until rmmod.  insmod clkon.ko compat=qcom,lcc-msm8960 idx=11[,10,...]
 * (LCC 11 = SPS_SLIMBUS_CLK: the SLIMbus BAM, which the LPASS Q6 needs for its port data pipes.)
 */
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/module.h>
#include <linux/of.h>

static char *compat = "qcom,lcc-msm8960";
module_param(compat, charp, 0444);
static int idx[8] = { 11 };
static int nidx = 1;
module_param_array(idx, int, &nidx, 0444);
/* optional rate per clock (0 = leave as is), e.g. 23 (CODEC_I2S_SPKR_OSR_CLK, Tabla MCLK) 12288000 */
static int rate[8];
static int nrate;
module_param_array(rate, int, &nrate, 0444);

static struct clk *clks[8];

static int __init clkon_init(void)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, compat);
	struct of_phandle_args args = { .np = np, .args_count = 1 };
	int i;

	if (!np)
		return -ENODEV;
	for (i = 0; i < nidx; i++) {
		args.args[0] = idx[i];
		clks[i] = of_clk_get_from_provider(&args);
		if (IS_ERR(clks[i])) {
			pr_err("clkon: %s %d: %ld\n", compat, idx[i], PTR_ERR(clks[i]));
			clks[i] = NULL;
			continue;
		}
		if (i < nrate && rate[i])
			pr_info("clkon: %s %d set_rate %d: %d\n", compat, idx[i], rate[i],
				clk_set_rate(clks[i], rate[i]));
		pr_info("clkon: %s %d (%s) enable: %d, rate %lu\n", compat, idx[i],
			__clk_get_name(clks[i]), clk_prepare_enable(clks[i]), clk_get_rate(clks[i]));
	}
	of_node_put(np);
	return 0;
}

static void __exit clkon_exit(void)
{
	int i;

	for (i = 0; i < nidx; i++)
		if (clks[i]) {
			clk_disable_unprepare(clks[i]);
			clk_put(clks[i]);
		}
}

module_init(clkon_init);
module_exit(clkon_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925 debug: keep provider clocks enabled");
