# Stock firmware

This is the firmware that ships with the SDK. It is intentionally small:
two effects, four knobs, and the four panel buttons.

## Effects

1. **Drive** — DaisySP overdrive, with a one-pole high-pass in front and a
   one-pole tone low-pass after.
2. **Tremolo** — an LFO that rides the output level.

## Controls

| Control | Action |
| --- | --- |
| Knobs 1–4 | The four parameters on the current screen |
| Left button | Previous effect |
| Second button | Next effect |
| Third button | Previous parameter screen |
| Right button | Next parameter screen |
| Left footswitch | Bypass |

Each effect has two screens of four parameters. After a screen or effect
change, a knob does nothing until it catches the stored value, so paging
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

## Build and flash

From the SDK root:

```
make -C libDaisy
make -C DaisySP
make -C firmware
make -C firmware program-dfu
```

`make` at the SDK root also builds this firmware after the examples.
