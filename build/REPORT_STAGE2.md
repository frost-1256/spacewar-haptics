# EpiHaptics stage 2: driver 1.0.0.3 and EpiHaptics Studio 1.0.0.1

> The Studio has been replaced by 1.0.0.2, see `REPORT_STUDIO_1002.md`. The driver files below are still the current ones.

**Built, signed and tested on a PC. Nothing of this has run on the phone yet**, and nothing was committed.
Driver 1.0.0.2 vibrated on the phone (tick, click, heavy, double, thud, buzz; no errors, no watchdog stops).

## Driver 1.0.0.3

- **Access:** the user who is logged on at the device may open it for reading and writing, as with EpiGlyph:
  `D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)`. All limits for voltage, time and heat are in the driver, so any
  program of that user can make the phone vibrate, but not harm the motor by going past them.
- **First play without `probe`:** this already worked in 1.0.0.2, so no code changed. New tests cover it after a
  start and after sleep, for all three kinds of play, also with a blocked gate (no write, access denied).

## EpiHaptics Studio

| Page | |
|---|---|
| FEEDBACK | Master switch. Touch: on/off, strength, TICK/CLICK/THUD, shortest interval (45 ms), mouse clicks. Typing: on/off, strength, style |
| MUSIC | On/off, KICK PUNCH / BASS PULSE / BEAT + SNAP, strength, sensitivity, live meters |
| TESTER | Pads for all effects, buzz 200 ms, STOP, strength, state of the driver |
| SETTINGS | Background, start with Windows, Hide to tray, Exit, language |

After the first start touch and typing are on, music is off. The tray menu switches everything, touch, typing and
music. Window, tray, single instance and autostart work as in EpiGlyph Studio 1.0.0.4.

How it behaves:

- **Touch** comes from the raw reports of the touch screen. Only a new contact counts. A finger that the panel
  loses for less than the interval while it moves does not count again.
- **Touch keyboard:** its key arrives when the finger leaves, often later than 30 ms. So a key that was made by a
  program, and not by a device, is left out while a finger is down and for 150 ms after that. Everything else within
  30 ms is felt once.
- **On the TESTER page** touches do not add their own tick to that of the pad.
- **Never a queue:** only the newest hit waits, and feedback older than 80 ms is dropped. Fingers go before music.
- **Heat:** the Studio counts with the rule of the driver. Music stops at 60 %, so that touch always has room.
  Music plays at most about ten hits a second.
- **Idle:** with music off, the program sleeps until something is touched or typed.
- **Privacy:** key presses are only compared with the last press of the same key. Nothing is stored or sent. With
  "Typing" off, the program does not receive them.

Differences from EpiGlyph Studio in the sound analysis: small rises are amplified less, because a standing chord
would otherwise make the motor tick; and a snare waits 18 ms, so that a kick at the same time wins.

## Files

| SHA-256 | File |
|---|---|
| `7d77bfc3697445c3a0406345324387a1ac01cc85198f99ba212cc612e8e4f10e` | `build/driver/EpiHaptics.sys` |
| `055dc6616bc1c3f1462b000666d0e710b65a2245e9a659d21c2352ee1ba7d963` | `build/driver/EpiHaptics.inf` |
| `696e0f1c022a180dc40731f8afe41d8fb8a28c922bbeeab7ff24e300da71c75f` | `build/driver/epihaptics.cat` |
| `b93096feb51530d86d97cd66c74d151ca9e7e0d18b539f6108eed6683c31a190` | `build/epihaptics.exe` |
| `7501fa46103e9bab74af2b20aa1c230f4a8192f23d20bd9df7dedfd52fc9941e` | `build/EpiHapticsStudio.exe` |

## Results

| Check | Result |
|---|---|
| Build, ARM64, `/W4 /WX` | 0 warnings, 0 errors |
| Floating point in `EpiHaptics.sys` | 0 of 6606 instructions |
| `infverif /w /v`, `inf2cat` | valid; no errors, no warnings |
| `spmi_test`, `haptics_test`, `driver_test`, `cli_test` | passed |
| `studio_test`: settings, touches, keys, music, player | passed |
| `studio_ui_test`: pages, switches, pads, autostart in a private file, random input | passed |
| `studio_app_test.py`: the x64 program on a separate desktop | passed |
| `mutation_check.py` | 140 of 141 deliberate bugs noticed; after one more test the last one is noticed too |

Everything ran one after the other at idle priority. `mutation_check.py` does so by default now.

The music tests use synthetic drums at 1 % to 100 % volume and 90 to 174 bpm: each kick gives one hit within 45 ms.
Silence, line noise and a standing chord give none.

**Not covered by any test:**

- real touch reports of the FT3680 through Raw Input, and what the touch keyboard of Windows really sends;
- input while a program with administrator rights is in front;
- real music, and how the strengths feel;
- a real logon, the real taskbar, and battery use.

## On the phone

1. Administrator PowerShell, files in `C:\epihaptics`. Close programs that use the driver.

   ```
   cd C:\epihaptics
   .\devcon.exe update .\EpiHaptics.inf ROOT\EPIHAPTICS
   ```

2. **Without** administrator rights, as the user who logs on:

   ```
   C:\epihaptics\epihaptics.exe status
   C:\epihaptics\epihaptics.exe tick --strength 30
   C:\epihaptics\EpiHapticsStudio.exe
   ```

   `status` first says "not probed", and the tick is felt all the same. Before 1.0.0.3 this gave error 5.

3. TESTER: tap the pads, start BUZZ 200 and press STOP. The verdict is `SAFE_TO_DRIVE`.
4. FEEDBACK: tap, swipe and scroll in another program. One tick for each touch, none while swiping. If nothing
   is felt, look at HITS: if it does not count, the touch reports do not arrive.
5. Type on the touch keyboard: one tick for each key. Two ticks, or none, would be worth a report.
6. MUSIC: switch it on, play something with a clear kick at low and at high volume, then pause: it has to be quiet.
   Try it together with EpiGlyph Studio.
7. X and minimize hide the window and the haptics go on. The tray menu pauses them. A second start brings the
   window back.
8. Start with Windows, then sign out and in:

   ```
   C:\epihaptics\EpiHapticsStudio.exe --autostart on
   ```

   Run this as the user who logs on, from the final folder. From a SYSTEM task it changes the wrong profile.

To go back: `EpiHapticsStudio.exe --autostart off`, then Exit in the tray menu.
