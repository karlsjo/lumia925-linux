# Sleep project: how Windows puts the MSM8960 to sleep (reverse engineering, 2026-12-01)

Source: the phone's own `MainOS\Windows\System32\DRIVERS\QCpep8960.sys` (Qualcomm Power Engine
Plug-in, 900 KB; copied to `re/win-power/`, not in git). Tools: `re/pepstrings.sh`, `re/pepscan.py`,
`re/strctx.sh`, `re/strrange.sh`, `re/off2rva.py`, `re/ptrfind.py`, `re/hexat.sh`, `re/rawdis.py`,
`re/smcfind.py`, `re/qcpepreg.sh` (registry hive), plus the older `re/fn.py`, `re/callers.py`.

## What Windows does

* ACPI `\_SB.PEP0` (QCOM2021) config: `POWERCOLLAPSE` for CPU0 and CPU1, `PXO_SHUTDOWN` for the
  system; `EnablePCE = 1`, `EnableAVS = 0`.
* The driver contains Qualcomm's sleep/LPR framework (`src\asic\8960\krait\lpr_definition_rpm.c`).
  Low-power modes it combines (strings): `swfi_coreN.power_collapse`, `cpu_vddN.power_collapse`,
  `spm_coreN`, CPU1 uses `cpu_vdd1.power_collapse_ni`; deepest: `spm_core0.handshake_with_rpm +
  rpm.handshake + pxo.shutdown + vdd_dig.min_level_0 + l2_cache.no_retention + rpm_batch.send_handshake
  + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse`.
* Registry `HKLM\System\CurrentControlSet\Services\qcpep\Parameters` on this phone:
  `DisablePxoCxoSplit=1`, `EnableVrefBattTherm=1`, `SystemLatencyFlags=0` (no SAW overrides, so the
  built-in table below is what runs). Other tunables the driver reads: DisablePXO, DisableCpuVdd,
  DisableL2Collapse, DisableVddMin, DisableRpmHalt, Saw2SpmPmicDly, ...

## SAW2/SPM configuration (function 0x3cc98, table at VA 0x4c8ce8, 3 x 0x3c bytes: cpu0, cpu1, L2)

SAW bases: per-CPU local alias 0x02009000 (each Krait sees its own SAW there), globals 0x02089000
(cpu0), 0x02099000 (cpu1), L2 0x02012000. Register layout (SAW2 v1): CFG 0x08, VCTL 0x14,
SPM_CTL 0x20, PMIC_DLY 0x24, PMIC_DATA0 0x28, PMIC_DATA1 0x2c, RST? 0x30 (Windows sets bit0 first),
SEQ 0x80.

| Register | Downstream Android (board-8960.c) | Windows on this Lumia 925 |
|---|---|---|
| CFG | 0x1F | 0x1F |
| PMIC_DLY | 0x02020204 | 0x02000204 (only bits 0-2 of each byte written) |
| PMIC_DATA0 | 0x0060009C | 0x006000A4 |
| PMIC_DATA1 | 0x0000001C | 0x00000024 |
| VCTL level | - | 0xA4 |

PMIC_DATA0 is what the SPM writes to the Krait supply on wake-up. Reading 0x9C/0xA4 as PM8921 SMPS
advanced band 2 (0x80 | vprog, 750 mV + vprog x 12.5 mV): downstream restores ~1.10 V, Windows ~1.20 V
(above today's ~1.10-1.15 V at 918 MHz -> no undervolt risk). The decoding is an interpretation;
the safe fact is that these are the values Nokia ships for this exact hardware.

SPM sequences (VA 0x4c8b40, 16 bytes each), identical to downstream:

1. `00 24 54 10 09 03 01 10 54 30 0c 24 30 0f` cpu power collapse, no RPM (mode 2)
2. `00 24 54 10 09 07 01 0b 10 54 30 0c 24 30 0f` cpu power collapse with RPM handshake (mode 3)
3. `00 20 34 64 48 07 48 20 50 64 04 34 50 0f` L2 (mode 8)
4. `00 10 34 64 48 07 48 10 50 64 04 34 50 0f` L2 variant (mode 9)

## Entering power collapse (raw stub at RVA 0x40cb0, no .pdata)

Clean the whole L1 D-cache by set/way (`mcr p15,0,rX,c7,c10,2`), then `r0 = 0x00402000, r2 = 1,
smc #0` = legacy SCM service 1 (BOOT), command 2 (TERMINATE_PC). Same call as Linux
`qcom_scm_cpu_power_down()` used by `cpuidle-qcom-spm`. Only one SMC in the driver: the warm-boot
address is set elsewhere (HAL/UEFI); Linux sets its own with `qcom_scm_set_warm_boot_addr()`.

## Plan for Linux

1. Kernel: `QCOM_SPM` + `ARM_QCOM_SPM_CPUIDLE` with an msm8960 SAW entry in `drivers/soc/qcom/spm.c`
   using the Windows values above, **no regulator / no VCTL voltage changes** (old patch:
   `../cpuidle/0001-msm8960-spm-cpuidle.patch`, values to be replaced). SPC state off by default.
2. DT: saw nodes @0x2089000/0x2099000, `qcom,saw` + `cpu-idle-states` (qcom,idle-state-spc) in the
   cpu nodes.
3. Test from userspace after SSH is up: enable the SPC state on **CPU1 only** via
   `/sys/devices/system/cpu/cpu1/cpuidle/stateN/disable`, watch kmsg-stream + current (bms.py).
   Then CPU0. Then L2 / RPM-assisted modes (later: suspend, PXO shutdown).
