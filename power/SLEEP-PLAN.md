# Sleep project plan: towards Windows-like standby (started 2026-12-01)

Goal: screen-off standby close to Windows Phone (~10 mA) instead of today's ~135 mA (power collapse
per CPU, see SLEEP-RE.md). Downstream reference (CAF msm-3.0, `gp-b2g/gp-peak-kernel`) is in WSL
`/root/ref/sleep/` (fetch script `kernel-slim/fetch-sleep-ref.sh`) plus `/root/ref/board-8960.c`,
`devices-8960.c`.

## What the deeper modes need (downstream `msm_rpmrs_levels`, relative power)

| Mode | PXO | L2 | vdd_mem | vdd_dig | power |
|---|---|---|---|---|---|
| WFI | on | active | max | active | 784 |
| power collapse per CPU (done) | on | active | max | active | 228 |
| + L2 GDHS + RPM handshake | on | GDHS | max | active | 138 |
| + PXO off | off | GDHS | max | active | 68 |
| deepest | off | off | ret. high | ret. low | 2 |

* L2 SAW (0x02012000), Windows values: PMIC_DLY 0x02020202, PMIC_DATA0 0x00A000AE,
  PMIC_DATA1 0x00A00020 (= downstream); L2 sequences 3/4 from SLEEP-RE.md.
* RPM handshake: last CPU uses the "power collapse with RPM" sequence; RPM then applies the apps
  sleep set (qcom_rpm supports `QCOM_RPM_SLEEP_STATE`; today clk-rpm pins PXO/CXO on in both sets on
  purpose).
* PXO off kills the apps timers and GIC wake-up: wake-up interrupts go through the **virtual MPM**
  in RPM message RAM (request regs RPM+0x9d8, status RPM+0xdf8, IPC APCS_GCC+0x8 bit 1; pin map
  `msm_mpm_irqs_m2a` in devices-8960.c), timer wake-up through an RPM timed trigger. Mainline's
  `irq-qcom-mpm.c` (vMPM for RPM-SMD SoCs) may be adaptable.

## Milestones (each measurable and reversible)

1. **DONE 2026-12-01: CPU1 hotplug via power collapse** (cpuidle/0002, 5/5 offline/online cycles; fix: re-enable SGI 0 in cpu_die because ipi_teardown masks it) - `cpu_die` loops in SPC until woken by IPI; returning from
   cpu_die resuscitates the CPU through `secondary_start_kernel`. Test: offline/online CPU1 from
   userspace (a failure only leaves CPU1 offline).
2. **PARTLY DONE 2026-12-01: suspend skeleton** - s2idle (`echo freeze > /sys/power/state`) works with
   RTC wake-up, 3/3 x 120 s, **~51 mA** average (vs 133 mA idle), Wi-Fi/SSH come back by themselves
   (`power/suspend-test.sh`). Still to do: wake by power key, platform `mem` suspend ops for M3/M4.
   Original idea: **Suspend-to-RAM skeleton** (`echo mem > /sys/power/state`, CPU1 offline): CPU0 SPC, wake by power
   key / RTC (GIC still on). Hook into lumia-powerkey (screen off -> suspend) only after it is solid.
3. **L2 low power in suspend**: L2 SAW + L2 sequence (retention/GDHS), TZ flag L2 off where needed.
4. **RPM handshake + sleep set**: last-CPU sequence with RPM, lower sleep-set votes for buses/DDR.
5. **vMPM + PXO off**: MPM driver (pin map, wake-up config, IPC), RPM timed trigger for timers,
   allow PXO/CXO off in the sleep set, then vdd_dig/vdd_mem retention.
6. **Integration**: screen off -> suspend, wake on power key / Wi-Fi (Riva) / RTC alarms; measure.

Rules: risky steps start from userspace after SSH is up; kmsg-stream running on the PC; one
change per reboot; voltages only from Windows' or downstream tables.
