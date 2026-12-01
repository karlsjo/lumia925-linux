// SPDX-License-Identifier: GPL-2.0-only
/*
 * Lumia 925 restart/power-off via the MSM8960 PS_HOLD register.
 *
 * Mainline msm-poweroff (compatible "qcom,pshold") cannot bind on this board: the PS_HOLD register
 * 0x800820 lies inside the TLMM pinctrl region 0x800000-0x803fff, so its request_mem_region() fails
 * with -EBUSY. This module maps the register without requesting it and registers the same
 * sys-off handlers. Whether dropping PS_HOLD powers off or resets is decided by the PM8921
 * (PON_CNTL_1 WD_EN_RESET), which the pmic8xxx-pwrkey driver sets in its .shutdown callback
 * according to system_state -- so load pmic8xxx-pwrkey as well.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/reboot.h>

static void __iomem *ps_hold;
static struct sys_off_handler *h_restart, *h_poweroff;

static int lumia_pshold_drop(struct sys_off_data *data)
{
	pr_emerg("lumia-pshold: dropping PS_HOLD (%s)\n",
		 data->mode == SYS_OFF_MODE_RESTART ? "restart" : "power off");
	writel(0, ps_hold);
	mdelay(10000);
	pr_emerg("lumia-pshold: PMIC did not act on PS_HOLD\n");
	return NOTIFY_DONE;
}

static int __init lumia_pshold_init(void)
{
	struct device_node *np;
	int ret;

	np = of_find_compatible_node(NULL, NULL, "qcom,pshold");
	if (!np)
		return -ENODEV;
	ps_hold = of_iomap(np, 0);
	of_node_put(np);
	if (!ps_hold)
		return -ENOMEM;

	h_restart = register_sys_off_handler(SYS_OFF_MODE_RESTART, 192,
					     lumia_pshold_drop, NULL);
	if (IS_ERR(h_restart)) {
		ret = PTR_ERR(h_restart);
		goto err;
	}
	h_poweroff = register_sys_off_handler(SYS_OFF_MODE_POWER_OFF, SYS_OFF_PRIO_HIGH,
					      lumia_pshold_drop, NULL);
	if (IS_ERR(h_poweroff)) {
		ret = PTR_ERR(h_poweroff);
		unregister_sys_off_handler(h_restart);
		goto err;
	}
	pr_info("lumia-pshold: restart/power-off handlers registered\n");
	return 0;
err:
	iounmap(ps_hold);
	pr_err("lumia-pshold: register_sys_off_handler failed: %d\n", ret);
	return ret;
}

static void __exit lumia_pshold_exit(void)
{
	unregister_sys_off_handler(h_poweroff);
	unregister_sys_off_handler(h_restart);
	iounmap(ps_hold);
}

module_init(lumia_pshold_init);
module_exit(lumia_pshold_exit);
MODULE_DESCRIPTION("Lumia 925 PS_HOLD restart/power-off");
MODULE_LICENSE("GPL");
