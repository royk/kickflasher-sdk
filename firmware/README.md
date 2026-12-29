# Stock firmware

This is the firmware that ships with the SDK. It is intentionally small:
four effects, four knobs, and the four panel buttons.

## Effects

1. **Drive** — DaisySP overdrive, with a one-pole high-pass in front and a
   one-pole tone low-pass after.
2. **Tremolo** — an LFO that rides the output level.
3. **Ducker** — a compressor keyed from IN 3. The level of IN 3 turns IN 1 and
   IN 2 down. On the screen a hydraulic press squeezes the audio as you
   hear it, and a conveyor belt carries it away. The gauge shows IN 3, with the threshold in red.
4. **Freeze** — an overdub loop and a freeze that repeats the last bars you heard.
   It comes after the other three and keeps running when you switch between them.

## Controls

| Control | Action |
| --- | --- |
| Knobs 1–4 | The four parameters on the current screen |
| Left button | Previous effect |
| Second button | Next effect |
| Third button | Previous parameter screen |
| Right button | Next parameter screen |
| Left footswitch | Bypass. On the Freeze screen: Dry In |
| Right footswitch | Freeze, on every screen |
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
gets brighter with the level of IN 3, the right ring with the gain reduction, up
to 24 dB.

### Freeze

| Screen | Knob 1 | Knob 2 | Knob 3 | Knob 4 |
| --- | --- | --- | --- | --- |
| 1 | Amount | Blend | Length | Highpass |
| 2 | Freeze | Fade in | Fade out | Tempo |

The last effect you had on the screen goes into Freeze. Bypass it there for a clean
sound.

- **Overdub loop.** The left footswitch (Dry In) feeds what you play into a loop of
  Length bars. Amount is how much of it stays on each pass, Blend how loud it is, and
  Highpass thins out what you hear of it.
- **Freeze.** The right footswitch arms it. On the next bar, the last 1, 2, 4, or 8 bars
  you heard start to repeat, your dry sound is muted, and the overdub loop empties.
  Press again to let go on the next bar. Pressing while it is armed cancels.
- **Fade in** is how the freeze takes over from your live sound: at once on the bar line,
  or as a crossfade over 4 or 8 bars.
- **Fade out** is how it gives way when you let go: within a beat, or over 4 or 8 bars.
- **Tempo** is 60 to 180 BPM. To tap it, go to the Freeze screen and hold the left
  footswitch until it says TAP NOW, let go, and tap. The first tap is beat one. It is
  set when you stop tapping.
- **MIDI clock** at the MIDI IN jack replaces the tempo knob and tapping while it runs, from
  30 to 300 BPM. The screen shows SYNC. Start begins at bar 1, and a freeze lands on the
  sender's bar lines. Stop silences the loops, and they come back on Start or Continue. If the
  clock goes missing without a Stop, the pedal goes on alone at the last tempo. After a Stop,
  once the sender's ticks have ended too, turning Tempo or tapping starts the pedal's own
  clock again.

On the screen, the loop is a conveyor belt under a furnace. New sound is hot and cools
down. The freezer has a mould for each bar of the Freeze length. They fill with what you
hear and move up on every bar line, so they always show what a freeze would hold.

When you freeze, a wall of frost moves across the moulds. Behind it is the frozen loop,
ahead of it your live sound, in the proportion you hear them. It jumps across, or takes
as long as the fade, and the screen says FREEZING or THAWING meanwhile. The meters LIVE,
ICE, and LOOP show how far each one is faded in, and how loud it is now. Nothing is kept when the power goes off.

`freeze/` is the engine, `BarClock` the tempo, and `FreezeScene` the picture. The engine
takes 61.6 of the 64 MB of SDRAM.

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
