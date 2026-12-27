# EpiHaptics Studio 1.0.0.2: faster

**Built, signed and tested on a PC, not yet on the phone.** Only `EpiHapticsStudio.exe` changed. Driver 1.0.0.3 and
`epihaptics.exe` are the same files as before.

| | SHA-256 |
|---|---|
| `EpiHapticsStudio.exe` | `6ae4f4139031504e54d542757cb2287a0f258dd579ba3bdecf00d98873347c0d` |

## Music

- **Most hits a second:** new slider, 8 to 30, default 25. It was fixed at about 10.
- **The limit was only half of the problem.** The sound analysis came from the Glyph lights and lost fast drums:
  with the limit alone raised, 14 kicks a second gave no hit at all, and a roll of 28 strokes gave 12. It now also
  looks for the climb out of the last dip.

  | Synthetic drums | felt a second |
  |---|---|
  | kicks, 6 / 10 / 14 / 18 a second | each one |
  | rolls, 8 to 28 a second, limit 30 | at least 85 %, mostly all |
  | rolls, 45 a second | about 18: they melt into noise |
  | songs with 90, 128 and 174 bpm | each kick exactly once, at 1 % to 100 % volume |

- A drum that comes during the pause after a hit waits up to 50 ms and is no longer lost.
- **Close hits are short:** below 160 ms a CLICK instead of HEAVY or THUD, below 75 ms a TICK.
- BASS PULSE goes on every 65 ms instead of 160. A snare waits 12 ms for a kick instead of 18.

## Heat

- Music may use 85 % of the budget (60 % before). The rest is for the fingers.
- From 55 % on, HEAVY and THUD become CLICK and the strength goes down bit by bit, to a half at 85 %. A fast passage
  so settles at a steady strength. Fixed steps made it swing between strong and weak.
- If a hit still does not fit, a lighter one is played, for fingers too. In the test, 30 HEAVY a second for 20 s
  left out none and never went past the rule of the driver.

## Touch

- Shortest interval: 15 ms at least, 25 ms by default. Settings of 1.0.0.1 with the old default of 45 ms change to
  25; any other value stays.
- Two touches, or two keys, no longer block each other for 30 ms. Only a touch and a key together are one hit.
- A finger that the panel loses for less than 30 ms while it moves still does not count again.

## What limits the rate now

The driver brakes the motor for about 18 ms after a TICK or CLICK, and a new hit waits for that. From its code I expect
some 25 to 30 hits a second at best. This is an estimate, not a measurement. The motor itself needs a few periods of
6 ms to come to rest, so above about 20 a second single hits may feel like one rough buzz. If the slider makes no
difference up there, the brake in the driver would be the next thing to change.

## Tests

ARM64 build: `/W4 /WX`, 0 warnings. `studio_test`, `studio_ui_test` and `studio_app_test.py` pass. Planted bugs in the
Studio: 44 of 44 noticed. Everything ran one after the other at idle priority.

`mutation_check.py` counted a test that was killed from outside as "noticed". That is fixed: without a reason, it no
longer counts.

Not covered: real music, and how it feels.

## On the phone

1. Tray icon, Exit. Copy the new file over the old one and start it. The driver stays.
2. MUSIC, BEAT + SNAP, something with fast hi-hats or drum rolls. Move "Most hits a second" between 8 and 30.
3. Let a fast song run for a minute: the hits must not stop. HEAT stays at 85 % or less without touching.
4. Tap quickly with two fingers. Swipe: still no buzzing.
