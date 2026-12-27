# PM8350B HV haptics over the SPMI PMIC arbiter

What EpiHaptics relies on, where it comes from, and what is still open. EpiHaptics is an independent
open-source driver based on reverse engineering; it contains no Qualcomm code.

Sources, with the tags used below:

| Tag | Source |
|---|---|
| DTS | `spacewar.dts`, device tree of the phone: `qcom,spmi@c440000`, `qcom,hv-haptics@f000` |
| KO | stock modules `qcom-hv-haptics.ko` and `spmi-pmic-arb.ko`, disassembled |
| SRC | the published GPL source of the same two drivers (LineageOS `android_kernel_nothing_sm7325`), read for register names and bit fields; the offsets were checked against KO |
| XBL | `PmicDxe.efi` from the firmware of this phone, disassembled |
| EXT | register reads of a PM8350B in another phone (realme GT 2 Pro), published in [omnipha/linux-qualcomm-sm8450 #23](https://github.com/omnipha/linux-qualcomm-sm8450/issues/23) |
| LIVE | `epihaptics probe` 1.0.0.1 on a Nothing Phone (1), 2026-12-27: 100 reads, 0 writes, 0 errors. With 1.0.0.2, the same day: tick, click, heavy, double, thud and 400 ms of DIRECT_PLAY were all felt, FAULT_STATUS 0x00, no SPMI errors, no watchdog stops |

## 1. PMIC arbiter version 5

| Region (DTS) | Physical | Size | Use here |
|---|---|---|---|
| core | 0x0C440000 | 0x1100 | read: version, APID map |
| cnfg | 0x0C40A000 | 0x26000 | read, first page only: owners |
| obsrvr | 0x0E600000 | 0x100000 | SPMI reads, only the 4 KiB pages with our APIDs |
| chnls | 0x0C600000 | 0x2000000 | SPMI writes, only the first 4 KiB of the APIDs of HAP_CFG and HAP_PTN |
| intr | 0x0E700000 | 0xA0000 | never mapped |

`qcom,ee = 0`: Windows runs in the execution environment (EE) that Android uses, APPS.

**Discovery** (KO `spmi_pmic_arb_probe`, `pmic_arb_apid_map_offset_v5`)

- `core + 0x000`: version. 0x5xxxxxxx is version 5; anything else closes the gate.
- `core + 0x900 + 4 * APID`, APID 0..511: bits 19:8 PPID, bit 24 interrupt owner. 0: unused.
- PPID = slave ID << 8 | peripheral. PM8350B is slave 3: HAP_CFG 0x3F0, HAP_PTN 0x3F1, HAP_BOOST 0x3F2.
- `cnfg + 0x700 + 4 * APID`: bits 2:0 EE that may write.
- Several APIDs may lead to one PPID. Linux writes through the one that its EE owns. EpiHaptics does the
  same, but refuses to choose if there are several.
- LIVE: version 0x50020000; HAP_CFG APID 161, EE 0; HAP_PTN APID 162, EE 0; HAP_BOOST APID 40, **EE 3**; one
  APID each. EE 0 may read HAP_BOOST through obsrvr but not write it. The gate demands EE 0 for the two
  peripherals that are written, and accepts any owner for HAP_BOOST.

**Channels** (KO `pmic_arb_offset_v5`, `pmic_arb_fmt_cmd_v2`, `pmic_arb_read_cmd`, `pmic_arb_wait_for_done`)

- Read: `obsrvr + EE * 0x10000 + APID * 0x80`. Write: `chnls + APID * 0x10000`.

| Offset | Register | |
|---|---|---|
| 0x00 | CMD | 31:27 opcode, 11:4 register, 2:0 bytes - 1. Opcode 0 extended write long, 1 extended read long |
| 0x08 | STATUS | bit 0 done, 1 failure, 2 denied, 3 dropped |
| 0x10, 0x14 | WDATA0, WDATA1 | bytes 1..4, 5..8, little-endian |
| 0x18, 0x1C | RDATA0, RDATA1 | the same |

- Read: write CMD, poll STATUS until done (at most 1000 us), read RDATA.
- Write: WDATA0, WDATA1, then CMD; poll STATUS.
- **An SPMI read needs an MMIO write of CMD to obsrvr.** So "read-only" means: no SPMI write. The driver
  gives an observer channel nothing but opcode 1.
- There is no busy bit. A channel counts as idle unless our last command on it never reported done; then
  nothing new is sent before it does. Only stopping the motor goes ahead anyway.

## 2. The haptics block

Three peripherals of 256 registers: HAP_CFG 0xF000, HAP_PTN 0xF100, HAP_BOOST 0xF200 (DTS).

### Identity

| Peripheral | TYPE (0x04) | SUBTYPE (0x05) | Evidence |
|---|---|---|---|
| HAP_CFG | 0x15 | 0x0A | LIVE. XBL: type 0x15 with subtype 0x09 or 0x0A goes to the haptics driver, which asserts 0x0A. EXT: `f000: 00 02 00 05 15 0a` |
| HAP_PTN | 0x15 | 0x0B | LIVE |
| HAP_BOOST | 0x31 | 0x01 | LIVE |

The stock Linux driver never checks these. The registry values `Parameters\PatternId` and `BoostId` (type << 8 |
subtype) replace the last two; missing or 0 means the values above. A type of 0x00 or 0xFF is never accepted.

Accepted revisions: HAP_CFG and HAP_PTN REVISION2 (0x01) 1 or 2; HAP_BOOST 0.0 or 0.1. LIVE and EXT: 2, 2 and 0.1.
Revision 2 has another FIFO layout than revision 1. Revision 3 belongs to PMICs without this boost.

### HAP_CFG (KO, SRC)

| Offset | Register | Use |
|---|---|---|
| 0x09, 0x0A | STATUS_DATA | FIFO fill level, after MOD_STATUS_SEL = 5 and (revision 2) MOD_STATUS_XT = 0x80 |
| 0x0C | FAULT_STATUS | bit 2 short circuit, 1 auto resonance, 0 supply not ready |
| 0x46 | EN_CTL | bit 7 module on |
| 0x48 | VMAX | 50 mV per step |
| 0x49 | DRV_WF_SEL | 1:0 shape (1: sine), bit 4 = 0 two's complement |
| 0x4A | AUTO_SHUTDOWN_CFG | layout unknown, read only. LIVE: 0x00 |
| 0x4C | SPMI_PLAY | bit 7 play, 3 brake, 2:0 source: 0 FIFO, 1 DIRECT_PLAY, 2 PATTERN1, 3 PATTERN2, 4 SWR |
| 0x50 | BRAKE_MODE_CFG | 7:6 mode (1: closed loop), 3:2 sine gain, 1:0 shape |
| 0x5C, 0x5D | TLRA_OL | 12 bits, 5 us per step |
| 0x63 | AUTORES_CFG | bit 7 auto resonance |
| 0x66 | FAULT_CLR | 0x07 |
| 0x68 | VSET_CFG | bit 0 force "supply ready"; the stock driver sets it for every play |
| 0x72 | CAL_EN | 3:2 clock calibration, 1: automatic |

Period: 5880 us (DTS). With automatic calibration the value is scaled by 1024 / 1000 (KO, SRC):
5880 -> 6021 us -> 1204 = 0x4B4. Without it: 1176 = 0x498.

**Why not the period that the firmware leaves behind?** LIVE shows TLRA_OL = 0x0477. That is no calibration of
this motor: XBL writes the two bytes 0x04 and 0x77 as constants (`PmicDxe` 0x115AC and 0x115C8) before it lets
the motor run briefly at boot. 1143 * 5 us is 175 Hz, a generic starting point for auto resonance. With
automatic calibration, which is on (CAL_EN = 0x04), it even stands for 5581 us or 179 Hz. The device tree gives
5880 us for the motor of this phone, and the stock driver uses that value for its effects, so EpiHaptics does
too. DIRECT_PLAY follows the real resonance anyway, because auto resonance is on.
What XBL measures goes to SDAM 0x9D46 and 0x9D47 (SRC). Reading it would need a fourth peripheral: a possible
improvement for the effects.

XBL ends that run with VMAX = 1400 mV, VMAX_HDRM = 0x0A, AUTORES_CFG = 0x0A and SPMI_PLAY = 0x01. LIVE shows
exactly these values, so nothing has touched the block between XBL and the probe.

### HAP_PTN (KO, SRC)

| Offset | Register | Use |
|---|---|---|
| 0x26 | DIRECT_PLAY | amplitude 0..255 of VMAX |
| 0x30, 0x31 | PTRN1_TLRA | like TLRA_OL |
| 0x34..0x4B | PTRN1_CFG | 8 samples of 3 bytes: length code (bit 7: double frequency), amplitude bit 8, amplitude 7:0 |
| 0x70..0x77 | BRAKE_AMP | 8 samples; stock `ff 3f 1f` (DTS) |
| revision 2: 0x20..0x23, 0x24, 0x2A | FIFO_DIN, PLAY_RATE, EMPTY_CFG | 640 samples, always four bytes in one transfer |
| revision 1: 0x21 then 0x20, 0x22, 0x23 | FIFO_DIN, PLAY_RATE, EMPTY_CFG | 104 samples of 9 bits, low byte first |

Length codes: 0 T, 1 T/2, 2 T/4, 3 T/8, 4 2T, 5 4T, 6 8T, FIFO only: 8 = 8 kHz. T is the LRA period.
DTS writes the samples of its effects as amplitude, length code, double frequency.

### HAP_BOOST (KO, SRC): only read

| Offset | Register | Use |
|---|---|---|
| 0x0B | STATUS4 | bit 0 busy |
| 0x41 | HW_CTRL_FOLLOW | bit 7: follows the requests of HAP_CFG |
| 0x46 | VREG_EN | bit 7 on |
| 0xF1 (0.0), 0x70 (0.1) | CLAMP | bit 0: at most 5 V |

## 3. Sequences

**Start**
1. SPMI_PLAY must not be playing already (that would be somebody else).
2. VMAX. EN_CTL is on since the boot. It is switched off and on again, with 100 us in between, before a FIFO as
   in the stock driver, and also if it was off.
3. Shape, closed-loop brake, automatic calibration, auto resonance (on for DIRECT_PLAY, off otherwise), TLRA_OL.
4. BRAKE_AMP if the effect brakes. Then the source: DIRECT_PLAY amplitude; or PTRN1_TLRA and PTRN1_CFG;
   or play rate, FIFO empty?, FIFO_DIN, EMPTY_CFG = 0.
5. Wait until the boost converter is in standby: VREG_EN and STATUS4 clear, at most 20 ms.
6. FAULT_CLR = 7, VSET_CFG bit 0 = 1, SPMI_PLAY = 0x80 | brake << 3 | source.
7. After 500 us: FAULT_STATUS. A short circuit stops at once.

**End**: SPMI_PLAY without bit 7 but with brake, three periods, then SPMI_PLAY = 0, read back, up to three times;
then VREG_EN and STATUS4 have to show within 20 ms that the boost converter is off. VSET_CFG bit 0, the
amplitude and the FIFO rate are put back. A stop on request, sleep and removal skip the brake.

**EN_CTL stays 0x80.** It is cleared only after a short circuit, by the backstop, if SPMI_PLAY cannot be cleared,
or if the converter stays on (`BoostStayedOn`). The next play switches it on again.

### Does SPMI_PLAY alone stop the motor?

| Source | Evidence |
|---|---|
| DIRECT_PLAY | XBL starts the motor of this phone with 0x81 and stops it with 0x01; it never writes EN_CTL. LIVE: EN_CTL = 0x80, SPMI_PLAY = 0x01, VREG_EN = 0, and the phone does not vibrate |
| PATTERN, FIFO | KO: one function stops all sources, and it only clears bit 7 of SPMI_PLAY. EN_CTL is cleared for system sleep and before a FIFO, never to stop |

For patterns this is how the stock driver works, not a measurement. That is why every stop looks at the boost
converter: without it the motor has no supply. Patterns also end by themselves after eight samples.

### Is SDAM or PBS needed?

- `hap_cfg_sdam` is `sdam@9d00` of the PMK8350 (PPID 0x09D). The stock driver writes 1 or 2 to 0x9D42 and
  then 1 to 0x9DE5, **after** SPMI_PLAY. This starts a PBS sequence that keeps the boost converter on for 2 s
  between effects. If the node is missing, the stock driver goes on without it.
- `qcom,pbs-client` (0x1900) is only triggered for the impedance measurement of the calibration.
- `hap_cl_brake` (0x717C) stores a calibration result.

So none of them is part of the play sequence, provided that HAP_BOOST follows HAP_CFG in hardware. This is
an inference from the code. The probe therefore demands HW_CTRL_FOLLOW bit 7, and the gate stays closed
without it. LIVE: 0xE0, bit 7 is set. EXT played with PBS in place, so it does not prove the case without.

## 4. Limits

| | Limit | Origin |
|---|---|---|
| DIRECT_PLAY | VMAX code 25 = 1250 mV (limit 1270), 1..2000 ms | `qcom,Vrms_mv` |
| Effects, FIFO | 3600 mV, 500 ms | `qcom,wf-vmax-mv` |
| Above 3600 mV, only on explicit request | 9150 mV, 50 ms, before it a rest of 20 pulse lengths | `qcom,vmax-mv` |
| Heat | leaky bucket of V^2 * t: holds one 9150 mV pulse of 50 ms, leaks at 1270 mV | own rule |

The heat rule lets about ten clicks per second through for ever and much faster bursts of some 30. It is a
model and not a measurement of the coil.

**Watchdog.** StopTimer (passive level) ends every play. Backstop (dispatch level, needs only the bus lock) is
armed before the motor starts and fires 400 ms after the planned end; after that no PLAY gets through until
the next request. Patterns and FIFO data also end by themselves in the hardware. For DIRECT_PLAY no such
limit is known: AUTO_SHUTDOWN_CFG may be one, but its layout is not.
**If Windows itself crashes during `buzz`, nothing in software stops the motor.** It can then vibrate at up to
1250 mV until the PMIC is reset.

**Writes** need an open gate, a register on the list `WriteListed`, and the channel of an APID that EE 0 owns.
The ownership is read again before every play.

## 5. Coexistence with qcspmi

- `qcspmi` drives the same arbiter for `ACPI\QCOM0A0B`. The hardware serves the channels independently and
  arbitrates the bus; Linux, the modem and the ADSP use it at the same time in the same way.
- What two drivers must not share is a channel. No Windows driver uses PPID 0x3F0..0x3F2: `HWN1`
  (`QCOM0A69`) is disabled in the DSDT and its driver is not installed.
  **Do not enable HWN1 together with EpiHaptics.**
- No interrupt is enabled, acknowledged or masked. A pending haptics interrupt stays with `qcspmi`.
- The audio path (SWR) can play through the same block. Windows has no driver for that either; if
  SPMI_PLAY is already playing, a play request is refused.

## 6. Still open

The first plays (LIVE) have settled the main question: the boost converter follows HAP_CFG without PBS and SDAM.

1. Whether it goes to standby within 20 ms after every stop. If not, `status` shows "the boost converter stayed
   on", and EN_CTL is 0 until the next play.
2. The FIFO, effect 0..5 and voltages above 3600 mV have not been played on the phone.
3. How the effects at 5880 us compare with the real resonance of the motor.
4. Android still vibrates after a warm reboot from Windows.
