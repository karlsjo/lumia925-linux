# Power and battery (Lumia 925)

Measured with the PM8921 BMS coulomb counter: `bms/lumia-bms.ko` + `bms/bms.py [interval] [count]`
(mA, + = discharge; phone **unplugged**, otherwise the charger current hides everything).

## Where the current goes (screen off, idle)

| Change | Effect | State |
|---|---|---|
| RPM bus votes from INT_MAX to real rates (`lumia-busvotes`, `bms/lumia-rpmvote.ko`) | -35 mA | deployed |
| Panel sleep: DCS display off + sleep in, MDP refresh stop (`bms/lumia-panel.ko`, lumia-powerkey) | -68 mA | deployed |
| 12 unused GCC clocks (sdc3, usb_fs2, gsbi5/10, ce1, adm0, prng) via `bms/lumia-clkoff.ko` | ~1 mA | not worth it |
| Audio codec + SLIMbus channel down | 0 mA | - |
| MMSS footswitches GFX/VED/VFE/VPE/ROT collapsed | ~0 mA | - |
| Wi-Fi interface down | small | - |

Baseline now **~296 mA** (~3-4 h standby). Not from: the modem (not running: no modem SMD channels),
overvoltage (S5 = Krait core 0 ~1.10-1.15 V at 918 MHz, S3 1.05 V - normal), branch clocks.
What remains is the whole SoC staying awake: DDR at 400 MHz without self-refresh, Krait + L2 at
918 MHz with only WFI, XO on, display PLL/clocks. The real fix is sleep (CPU power collapse via
SAW/SPM, RPM sleep sets, suspend) - see `../cpuidle/`.

## Dangerous: MMCC clocks

UEFI leaves the AXI and AHB clocks of every multimedia block running (`mmccdump.py`, read-only, table
`mmcc-branches.txt` from mmcc-msm8960.c). **Gating them with raw register writes hangs the SoC
instantly** (tested 2026-12-01: the GPU group `gmem_axi`/`gfx2d0/1_ahb`/`gfx3d_ahb`, no kernel
message, forced restart needed). The block's AXI port must be halted on the MMSS fabric first; the
kernel's MMCC driver would do the same unsafe write, so it does not help either.
`mmccgate.py` / `mmccgate-test.sh` are kept only as a record - do not run them.

## Tools

* `bms/lumia-bms.ko`: `/sys/kernel/debug/lumia-bms` (current) and `lumia-pmread` (safe single PMIC
  register reads: `echo "0x1d0 0x40" > lumia-pmread; cat lumia-pmread`). Never loop-read the whole
  regmap `registers` file.
* `bms/lumia-clkoff.ko`: `echo "off NAME"` / `"on NAME"` for a fixed list of harmless GCC clocks.
* `clkoff-test.sh`: measures each GCC clock off in turn.
* PMIC SMPS control registers: S1..S6 at 0x1d0 + 8*n (S1/S2/S4/S5 legacy mode, S3 advanced mode).
* Crash logging: pstore/ramoops does **not** survive a reset on this phone (header ECC errors every
  boot). Use `../crashlog/kmsg-stream.sh` on the PC instead (streams `/proc/kmsg` over SSH).
