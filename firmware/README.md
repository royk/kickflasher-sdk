# Stock firmware

This is the firmware that ships with the SDK. It is intentionally small:
three effects, four knobs, and the four panel buttons.

## Effects

1. **Drive** — DaisySP overdrive, with a one-pole high-pass in front and a
   one-pole tone low-pass after.
2. **Tremolo** — an LFO that rides the output level.
3. **Ducker** — a compressor keyed from IN 3. The level of IN 3 turns IN 1 and
   IN 2 down. On the screen the audio rides a conveyor belt and a hydraulic
   press squeezes it. The gauge shows IN 3, with the threshold in red.

## Controls

| Control | Action |
| --- | --- |
| Knobs 1–4 | The four parameters on the current screen |
| Left button | Previous effect |
| Second button | Next effect |
| Third button | Previous parameter screen |
| Right button | Next parameter screen |
| Left footswitch | Bypass |
| Both footswitches, 1.5 s | Update mode: wait for new firmware over USB |

Each effect has two screens of four parameters. After a screen or effect
change, a knob does nothing until it reaches or passes the stored value, so paging
does not jump the sound.

### Drive

| Screen | Knob 1 | Knob 2 | Knob 3 | Knob 4 |
| --- | --- | --- | --- | --- |
| 1 | Drive | Tone | Mix | Level |
| 2 | Input | Highpass | Bias | Hard |

### Tremolo

| Screen | Knob 1 | Knob 2 | Knob 3 | Knob 4 |
| --- | --- | --- | --- | --- |
| 1 | Rate | Depth | Mix | Level |
| 2 | Wave | Stereo | Smooth | Pulse |

### Ducker

| Screen | Knob 1 | Knob 2 | Knob 3 | Knob 4 |
| --- | --- | --- | --- | --- |
| 1 | Threshold | Ratio | Attack | Release |
| 2 | Range | Hold | Key | Level |

Range is the most it may turn down. Key filters what it hears of IN 3: left is
only the lows, the middle is everything, right is only the highs. The left ring
shows the level of IN 3, the right ring the gain reduction at 2 dB per LED.

`main.cpp` holds the controls, Drive, and Tremolo. `Ducker` is the sound and
`PressScene` the picture of the Ducker; neither touches the hardware.

## Build and flash

From the SDK root:

```
make -C libDaisy
make -C DaisySP
make -C firmware
make -C firmware flash
```

See [Flashing](../README.md#flashing) for how to put the pedal into update mode.
`make` at the SDK root also builds this firmware after the examples.
