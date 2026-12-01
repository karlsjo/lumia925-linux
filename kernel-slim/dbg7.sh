cd /root/slim-src
grep -n "gic_cpu_if_down\|CPUHP_AP_IRQ_GIC\|gic_starting_cpu\|cpuhp_setup_state" drivers/irqchip/irq-gic.c | head
grep -n "irq_migrate_all_off_this_cpu\|gic_cpu_if_down\|cpu_die\|cpuhp" arch/arm/kernel/smp.c | head
sed -n '/^int __cpu_disable/,/^}/p' arch/arm/kernel/smp.c | head -40
