#!/usr/bin/python3
# Hotplug fix 1: __cpu_disable() -> ipi_teardown() masks the IPIs of the dying CPU, so the wake-up IPI
# (IPI_WAKEUP = SGI 0) never reached the GIC CPU interface and the SPM never woke the core.
# cpu_die() now re-enables SGI 0 for itself (GICD_ISENABLER0 is banked per CPU) before sleeping.
import sys
p = "/root/slim-src/arch/arm/mach-qcom/platsmp.c"
s = open(p).read()
if "lumia_park_gicd" in s:
    print("already patched"); sys.exit(0)

s = s.replace("static bool lumia_park_warm_boot_ok;\n",
              "static bool lumia_park_warm_boot_ok;\nstatic void __iomem *lumia_park_gicd;	/* GIC distributor */\n", 1)

old = """	per_cpu(lumia_park_spm, cpu) = lumia_park_find_spm(cpu);
"""
new = """	per_cpu(lumia_park_spm, cpu) = lumia_park_find_spm(cpu);
	if (!lumia_park_gicd) {
		np = of_find_compatible_node(NULL, NULL, "qcom,msm-qgic2");
		if (np) {
			lumia_park_gicd = of_iomap(np, 0);
			of_node_put(np);
		}
	}
"""
assert old in s
s = s.replace(old, new, 1)

old = """	if (!per_cpu(lumia_park_spm, cpu) || !lumia_park_warm_boot_ok)
		return -EPERM;"""
new = """	if (!per_cpu(lumia_park_spm, cpu) || !lumia_park_warm_boot_ok || !lumia_park_gicd)
		return -EPERM;"""
assert old in s
s = s.replace(old, new, 1)

old = """	struct spm_driver_data *drv = per_cpu(lumia_park_spm, cpu);

	while (!READ_ONCE(per_cpu(lumia_park_wake, cpu))) {"""
new = """	struct spm_driver_data *drv = per_cpu(lumia_park_spm, cpu);

	/* ipi_teardown() masked our IPIs: let the wake-up IPI (SGI 0) through again so a pending one
	 * wakes the SPM (CPU interrupts stay disabled; it is handled after the restart) */
	writel_relaxed(BIT(0), lumia_park_gicd + 0x100);	/* GICD_ISENABLER0, banked */
	dsb(sy);

	while (!READ_ONCE(per_cpu(lumia_park_wake, cpu))) {"""
assert old in s
s = s.replace(old, new, 1)
open(p, "w").write(s)
print("patched")
