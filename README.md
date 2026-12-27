# spacewar-haptics

Vibration on the Nothing Phone (1) (`spacewar`, SM7325) under Windows 11 ARM64: a driver for the haptics block of
the PM8350B, an app for touch, typing and music, and a command-line tool.

An independent open-source project, based on reverse engineering. Not affiliated with Nothing or Qualcomm.

**Status:** driver 1.0.0.3 and EpiHaptics Studio 1.0.0.1 run on the phone. Studio 1.0.0.2 is tested on a PC only.

## EpiHaptics Studio

- **FEEDBACK**: a short tick when a finger touches the screen, for every key, and if you like for mouse clicks.
  Swiping does not vibrate, held keys vibrate once, and a tap on the touch keyboard is felt once.
- **MUSIC**: follows what the speaker plays, at any volume: KICK PUNCH, BASS PULSE or BEAT + SNAP.
- **TESTER**: all effects, and the state of the driver.
- **SETTINGS**: background, start with Windows, language (English, Japanese).

It runs in the notification area; its menu can pause everything. It works next to EpiGlyph Studio.

**Privacy:** to vibrate for every key, the Studio receives the key presses of the whole session. It only uses them to
tell a new press from a held key. Nothing is stored or sent, and the program has no network code. With "Typing" off,
it does not receive them at all.

```
EpiHapticsStudio.exe [--tray] [--software] [--data DIR]
EpiHapticsStudio.exe --autostart on|off
```

## Driver

`EpiHaptics.sys` talks to the PMIC directly through the SPMI arbiter, without any change to the DSDT. Loading
it touches no hardware. Before the first write it checks the arbiter version, the owner and the identity of all
three haptics peripherals. If anything is unexpected, it stays `BLOCKED`.

Continuous vibration is limited to 1250 mV and 2 s, effects to 3600 mV; two timers stop the motor, and so do
sleep, shutdown and removal. Because all limits are in the driver, the user who is logged on may use it without
administrator rights. Details: [src/PM8350B_HAPTICS_SPEC.md](src/PM8350B_HAPTICS_SPEC.md).

Other programs can use it through [src/epihaptics_ioctl.h](src/epihaptics_ioctl.h).

## Command line

```
epihaptics probe                          read-only check: SAFE_TO_DRIVE or BLOCKED
epihaptics status
epihaptics stop
epihaptics tick | click | heavy | double | thud  [--strength 1..100]
epihaptics effect <0..5> [--strength 1..100]
epihaptics buzz <ms> [strength%]
epihaptics demo
```

Exit codes: 0 success, 1 failure, 2 wrong usage, 3 `probe` found a reason to block.

## Install

1. Install `EpiHaptics.inf` for a device node `ROOT\EPIHAPTICS`. Test signing has to be on.
2. Run `epihaptics probe`. It has to say `SAFE_TO_DRIVE`. If not, it lists the reasons; do not go on.
3. Start with `epihaptics tick --strength 30`, then `EpiHapticsStudio.exe`.

## Build

With an EWDK (28000) on `H:`, or `EWDK` set to its drive:

```
set CERT=<SHA-1 thumbprint of your test certificate>
src\build_epihaptics.cmd
tests\build_host_tests.cmd
tests\build_host_tests.cmd studio_app
python tests\studio_app_test.py
python tests\mutation_check.py
```

## License

MIT
