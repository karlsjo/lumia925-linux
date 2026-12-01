#!/usr/bin/python3
# Milestone 1 of the sleep plan: CPU hotplug for the Lumia parking-protocol CPUs.
# Patches /root/slim-src/arch/arm/mach-qcom/platsmp.c (backup .pre-hotplug):
#  * offline: the CPU loops in SPM power collapse (as cpuidle's "spc") until it is asked to come back
#  * online again: flag + wake-up IPI; returning from cpu_die() makes arch_cpu_idle_dead() restart the
#    CPU through secondary_start_kernel (no reset, no mailbox)
#  * first online still uses the UEFI parking-protocol mailbox
import shutil, sys
p = "/root/slim-src/arch/arm/mach-qcom/platsmp.c"
s = open(p).read()
if "lumia_park_spm" in s:
    print("already patched"); sys.exit(0)
shutil.copy(p, p + ".pre-hotplug")

# headers
inc = "#include <linux/of_address.h>\n"
assert inc in s, "include anchor"
s = s.replace(inc, inc + """#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/cpu_pm.h>
#include <asm/suspend.h>
#include <soc/qcom/spm.h>
""", 1)

# state + helpers before lumia_park_boot_secondary
anchor = "static int lumia_park_boot_secondary(unsigned int cpu, struct task_struct *idle)\n{"
assert anchor in s
helpers = """/*
 * Hotplug for the parking-protocol CPUs (Lumia sleep plan, milestone 1). The parked core can only be
 * started once through the UEFI mailbox. Afterwards an offlined core sits in SPM power collapse
 * (same SAW setup and TrustZone call as cpuidle's "spc" state) and is woken by an IPI; returning
 * from cpu_die() lets arch_cpu_idle_dead() restart it through secondary_start_kernel.
 */
static DEFINE_PER_CPU(struct spm_driver_data *, lumia_park_spm);
static DEFINE_PER_CPU(bool, lumia_park_started);
static DEFINE_PER_CPU(int, lumia_park_wake);
static bool lumia_park_warm_boot_ok;

static struct spm_driver_data *lumia_park_find_spm(unsigned int cpu)
{
	struct device_node *cn, *sn;
	struct platform_device *pdev;
	struct spm_driver_data *drv = NULL;

	cn = of_get_cpu_node(cpu, NULL);
	if (!cn)
		return NULL;
	sn = of_parse_phandle(cn, "qcom,saw", 0);
	of_node_put(cn);
	if (!sn)
		return NULL;
	pdev = of_find_device_by_node(sn);
	of_node_put(sn);
	if (pdev) {
		drv = platform_get_drvdata(pdev);
		put_device(&pdev->dev);
	}
	return drv;
}

static int lumia_park_collapse(unsigned long unused)
{
	qcom_scm_cpu_power_down(QCOM_SCM_CPU_PWR_DOWN_L2_ON);
	return -1;	/* only reached if an interrupt was pending */
}

"""
s = s.replace(anchor, helpers + anchor, 1)

# boot_secondary: restart path + first-boot bookkeeping
old_head = anchor + """
	struct device_node *np;
	void __iomem *mbox;
	u32 addr;
	int ret;
"""
assert old_head in s, "boot_secondary head"
new_head = anchor + """
	struct device_node *np;
	void __iomem *mbox;
	u32 addr;
	int ret;

	if (per_cpu(lumia_park_started, cpu)) {
		/* offlined before: it waits in power collapse for this flag */
		WRITE_ONCE(per_cpu(lumia_park_wake, cpu), 1);
		dsb(ishst);
		arch_send_wakeup_ipi_mask(cpumask_of(cpu));
		return 0;
	}

	/* process context: cache what cpu_die() needs and register the TrustZone warm-boot entry */
	per_cpu(lumia_park_spm, cpu) = lumia_park_find_spm(cpu);
	if (per_cpu(lumia_park_spm, cpu) && qcom_scm_is_available() &&
	    !qcom_scm_set_warm_boot_addr(cpu_resume_arm))
		lumia_park_warm_boot_ok = true;
"""
s = s.replace(old_head, new_head, 1)

old_tail = """	arch_send_wakeup_ipi_mask(cpumask_of(cpu));

	iounmap(mbox);
	return 0;
}
"""
assert old_tail in s, "boot_secondary tail"
s = s.replace(old_tail, """	arch_send_wakeup_ipi_mask(cpumask_of(cpu));

	iounmap(mbox);
	per_cpu(lumia_park_started, cpu) = true;
	return 0;
}
""", 1)

# cpu_disable / cpu_die
old_dis = s[s.index("#ifdef CONFIG_HOTPLUG_CPU\n/*\n * An offlined core would sit in qcom_cpu_die()"):s.index("static const struct smp_operations lumia_park_smp_ops")]
new_dis = """#ifdef CONFIG_HOTPLUG_CPU
/* Offlining needs the SAW and the warm-boot entry; without them the core could not come back. */
static int lumia_park_cpu_disable(unsigned int cpu)
{
	if (!per_cpu(lumia_park_spm, cpu) || !lumia_park_warm_boot_ok)
		return -EPERM;
	WRITE_ONCE(per_cpu(lumia_park_wake, cpu), 0);
	return 0;
}

static void lumia_park_cpu_die(unsigned int cpu)
{
	struct spm_driver_data *drv = per_cpu(lumia_park_spm, cpu);

	while (!READ_ONCE(per_cpu(lumia_park_wake, cpu))) {
		cpu_pm_enter();
		spm_set_low_power_mode(drv, PM_SLEEP_MODE_SPC);
		cpu_suspend(0, lumia_park_collapse);
		spm_set_low_power_mode(drv, PM_SLEEP_MODE_STBY);
		cpu_pm_exit();
	}
	WRITE_ONCE(per_cpu(lumia_park_wake, cpu), 0);
	/* return: arch_cpu_idle_dead() restarts this CPU via secondary_start_kernel */
}
#endif

"""
s = s.replace(old_dis, new_dis, 1)
s = s.replace("""	.smp_boot_secondary	= lumia_park_boot_secondary,
#ifdef CONFIG_HOTPLUG_CPU
	.cpu_die		= qcom_cpu_die,
	.cpu_disable		= lumia_park_cpu_disable,""", """	.smp_boot_secondary	= lumia_park_boot_secondary,
#ifdef CONFIG_HOTPLUG_CPU
	.cpu_die		= lumia_park_cpu_die,
	.cpu_disable		= lumia_park_cpu_disable,""", 1)
assert ".cpu_die		= lumia_park_cpu_die," in s
open(p, "w").write(s)
print("patched")
