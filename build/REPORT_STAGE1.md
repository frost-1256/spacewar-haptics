# EpiHaptics 1.0.0.2, stage 1

Version 1.0.0.1 read the hardware of the phone without a problem. 1.0.0.2 uses what it found and should report
`SAFE_TO_DRIVE`. It has been built and tested on the host only: **nothing has been played on the phone yet.**
Nothing was committed.

## The probe of the phone (1.0.0.1, 2026-12-27)

100 SPMI reads, 0 writes, 0 errors. Arbiter 0x50020000 (v5).

| Peripheral | PPID | APID | Owner | Type / subtype | Revision |
|---|---|---|---|---|---|
| HAP_CFG | 0x3F0 | 161 | EE0 | 0x15 / 0x0A | 2.0 |
| HAP_PTN | 0x3F1 | 162 | EE0 | 0x15 / 0x0B | 2.0 |
| HAP_BOOST | 0x3F2 | 40 | **EE3** | 0x31 / 0x01 | 0.1 |

Each one has exactly one APID.

| Register | Value | | Register | Value |
|---|---|---|---|---|
| F00C FAULT_STATUS | 0x00 | | F063 AUTORES_CFG | 0x0A |
| F046 EN_CTL | 0x80 | | F067 VMAX_HDRM | 0x0A |
| F048 VMAX | 0x1C | | F072 CAL_EN | 0x04 |
| F049 DRV_WF_SEL | 0x11 | | F108 FIFO_READY_STS | 0x01 |
| F04A AUTO_SHUTDOWN_CFG | 0x00 | | F126 DIRECT_PLAY | 0xFF |
| F04C SPMI_PLAY | 0x01 | | F130/31 PTRN1_TLRA | 0x04 0x77 |
| F04E SWR_ACCESS | 0xE0 | | F241 HW_CTRL_FOLLOW | 0xE0 |
| F050 BRAKE_MODE_CFG | 0x41 | | F246 VREG_EN | 0x00 |
| F05C/5D TLRA_OL | 0x04 0x77 | | F270 V0P1_CLAMP | 0x00 |

## What changed

1. **IDs.** 0x150A, 0x150B and 0x3101 are built in. `PatternId` and `BoostId` in the registry can still replace the
   last two. The zeros that 1.0.0.1 has left there mean "built-in", so an update needs no cleaning up.
2. **Owner.** HAP_CFG and HAP_PTN have to belong to EE0. HAP_BOOST may belong to anyone, because it is only read;
   it still needs exactly one APID, the right ID and HW_CTRL_FOLLOW bit 7.
3. **Stop.** SPMI_PLAY = 0, and EN_CTL stays at 0x80. EN_CTL is cleared only after a short circuit, by the
   watchdog backstop, or if the stop does not take effect. The next play switches it on again.
4. **New check after every stop:** the boost converter has to be off within 20 ms. If not, EN_CTL is cleared and
   `status` says so.
5. `probe` also lists STATUS_DATA (0xF009, 0xF00A).

## Two questions from the task

**Is TLRA_OL = 0x0477 a calibration of this motor? No, so it is not kept.** The XBL of the phone writes 0x04 and 0x77
as constants, then lets the motor run briefly at boot. 0x0477 is a nominal 175 Hz. EpiHaptics writes the period from
the device tree, 5880 us (0x04B4 with the clock correction), as the stock driver does. The value that XBL really
measures goes to a SDAM register, 0x9D46, which this driver does not read. That could improve the effects later.

**Does SPMI_PLAY = 0 alone stop the motor?**
- DIRECT_PLAY: yes. XBL itself stops the motor of this phone that way, without touching EN_CTL, and the probe
  found just that state with the converter off.
- Patterns and FIFO: the stock driver stops all sources in this way. That is strong evidence, but not a
  measurement on this phone. The new check of the converter covers the rest.

## Open risks

1. Whether the boost converter starts by following HAP_CFG alone, without the PBS sequence of the stock driver.
   HW_CTRL_FOLLOW says so; the first `tick` will show it. If not, the motor stays still or weak.
2. If the converter needs more than 20 ms to go off, each stop clears EN_CTL. Harmless, but `status` shows it, and
   then Android may not vibrate after a warm reboot.
3. There is no known hardware limit for DIRECT_PLAY (AUTO_SHUTDOWN_CFG is 0). If Windows crashes during `buzz`, the
   motor may run on, at up to 1250 mV, until the PMIC is reset.
4. The same applies to Android after a backstop or a short circuit: EN_CTL is 0 until the next play or a full
   power-off.
5. How the presets feel is not known.
6. Never enable `HWN1` in the DSDT together with this driver.

## Files

| SHA-256 | File |
|---|---|
| `bd6f8ee095dd197783436f35c4754f0950a25a0011f11ec8a339f326244a9035` | `build/driver/EpiHaptics.sys` |
| `d511d59cd609227777d54771e6b5627d3f2f3cb036fc756819efd99d0cc14b0a` | `build/driver/EpiHaptics.inf` |
| `c7f4e6d43cadd724a90825bae86762183a2b00841165fd176623e9b144382a94` | `build/driver/epihaptics.cat` |
| `236d6eaf0e7b9faaa9e9d4f88009e9652ada96f07f3ec3546b636926752766bb` | `build/epihaptics.exe` |

## Results

| Check | Result |
|---|---|
| Build, ARM64, `/W4 /WX`, WDF 1.31 | 0 warnings, 0 errors |
| Code analysis (`build_epihaptics.cmd analyze`) | 0 warnings |
| Floating point in `EpiHaptics.sys` | 0 of 6604 instructions |
| `infverif /w /v`, `inf2cat` | valid; no errors, no warnings |
| `spmi_test` | passed, 40339 checks |
| `haptics_test` | passed, 4787527 checks |
| `driver_test` | passed, 492240 checks |
| `cli_test` | passed, 56 checks |
| `mutation_check.py` | 107 of 107 deliberate bugs noticed |

The host model now starts with the APIDs, owners, IDs and most register values of the phone. A few registers hold other
bits on purpose, to show that the driver leaves them alone. How the motor and the converter react is still
an assumption of the model.

## On the phone

Administrator PowerShell, the driver files and `epihaptics.exe` in `C:\epihaptics`.

1. Update, then check again without writing:

   ```
   cd C:\epihaptics
   .\devcon.exe update .\EpiHaptics.inf ROOT\EPIHAPTICS
   .\epihaptics.exe probe
   ```

   Expected: `SAFE_TO_DRIVE`, HAP_BOOST owner EE3 "as expected", `0 writes`. **With `BLOCKED`, stop here.**

2. First movement, weak and short:

   ```
   .\epihaptics.exe tick --strength 30
   .\epihaptics.exe status
   .\epihaptics.exe probe
   ```

   `status`: `idle`, `last error none`, `last fault 0x00`, `0 by the watchdog`. `probe`: EN_CTL 0x80, SPMI_PLAY 0x00,
   VREG_EN 0x00.

3. If that is right, one after the other, with `status` in between:

   ```
   .\epihaptics.exe tick
   .\epihaptics.exe click
   .\epihaptics.exe effect 0
   .\epihaptics.exe buzz 200 50%
   .\epihaptics.exe buzz 2000
   .\epihaptics.exe stop
   .\epihaptics.exe demo
   ```

   `stop` has to end the 2 s at once.

4. Later: a warm reboot to Android, to see that it still vibrates.

If anything is wrong: `.\epihaptics.exe stop`, then `.\devcon.exe remove ROOT\EPIHAPTICS`. If the motor does not stop,
switch the phone off with the power key.
