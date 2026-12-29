# Stock firmware

This is the firmware that ships with the SDK. It is intentionally small:
six effects, an options screen, four knobs, and the four panel buttons.

## Effects

1. **Drive** — DaisySP overdrive, with a one-pole high-pass in front and a
   one-pole tone low-pass after.
2. **Tremolo** — an LFO that rides the output level.
3. **Delay** — stereo, with filtered repeats, ping-pong, and a time that can follow the tempo.
4. **Reverb** — stereo, from a small room to a 20 s tail.
5. **Ducker** — a compressor keyed from IN 3. The level of IN 3 turns the sound
   down, with its repeats and reverb. On the screen a hydraulic press squeezes the audio as you
   hear it, and a conveyor belt carries it away. The gauge shows IN 3, with the threshold in red.
6. **Freeze** — an overdub loop and a freeze that repeats the last bars you heard.

## Options: individual or series

The Options screen comes after Freeze. Its right two buttons choose how the effects work
together:

- **Individual** (the default): only the effect on the screen sounds, and none feeds another.
  Moving to another effect ends the one you leave, with its repeats, its reverb tail, or its
  frozen loop. Bypass applies to whichever effect is on the screen.
- **Series**: each effect has its own on and off, and stays on when you move to another.
  The sound goes through them in the order above. At first only Drive is on. A line along the
  top of every effect screen shows which ones are on.

On the Options screen the sound stays as it was, and the footswitches still work the last
effect you had on the screen. The pedal remembers the choice when the power goes off, but not which
effects were on. It is saved a second after you make it.

## Controls

| Control | Action |
| --- | --- |
| Knobs 1–4 | The four parameters on the current screen. They turn without end |
| Click a knob | Back to the default value |
| Left button | Previous effect |
| Second button | Next effect |
| Third button | Previous parameter screen. On the Options screen: Individual |
| Right button | Next parameter screen. On the Options screen: Series |
| Left footswitch | Effect on or off. On the Freeze screen: Dry In |
| Right footswitch | Freeze. In series on every screen, otherwise on the Freeze screen |
| Both footswitches, 1.5 s | Update mode: wait for new firmware over USB |

Each effect has two screens of four parameters. A knob always moves a value from where
it is, so changing the screen or effect never makes the sound jump. Slow turns move in
fine steps, fast ones in bigger steps.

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

### Delay

| Screen | Knob 1 | Knob 2 | Knob 3 | Knob 4 |
| --- | --- | --- | --- | --- |
| 1 | Time | Repeats | Mix | Level |
| 2 | Tone | Sync | Mod | Ping |

Time is 20 ms to 1.5 s. With Sync turned up past the middle, it is a note length instead, from 1/16 to
1/2, at the tempo of the Freeze screen or the MIDI clock. Tone darkens each repeat, Mod
makes it wobble like tape, and Ping moves from straight stereo to ping-pong.

### Reverb

| Screen | Knob 1 | Knob 2 | Knob 3 | Knob 4 |
| --- | --- | --- | --- | --- |
| 1 | Decay | Size | Mix | Level |
| 2 | Tone | Pre-delay | Low cut | Mod |

For Delay and Reverb, Mix leaves the dry sound alone up to the middle and then fades it out.
Level is unchanged in the middle and adds up to 12 dB.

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

In series, Freeze takes what comes out of the effects before it. Individually, it takes the
clean sound, and holds only what you played on its screen.

- **Overdub loop.** The left footswitch (Dry In) feeds what you play into a loop of
  Length bars. Amount is how much of it stays on each pass, Blend how loud it is, and
  Highpass thins out what you hear of it.
- **Freeze.** The right footswitch arms it. On the next bar, the last 1, 2, 4, or 8 bars
  you heard start to repeat, your dry sound is muted, and the overdub loop empties.
  Press again to let go on the next bar. Pressing while it is armed cancels.
- **Fade in** is how the freeze takes over from your live sound: at once on the bar line,
  or as a crossfade over 1, 4 or 8 bars.
- **Fade out** is how it gives way when you let go: over a beat, with your live sound back at once,
  or as a crossfade over 1, 4 or 8 bars. After 4 or 8, it can linger as long as Amount would keep it.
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
ICE, and LOOP show how far each one is faded in, and how loud it is now. No loop is kept when the power goes off.

`freeze/` is the engine, `BarClock` the tempo, and `FreezeScene` the picture. The engine
takes 61.6 of the 64 MB of SDRAM.

`main.cpp` holds the controls, the chain, Drive, and Tremolo. `Ducker` is the sound and
`PressScene` the picture of the Ducker. `Delay` and `Reverb` are the sound of those two, and
share `DelayLine.h`. None of them touches the hardware. The routing choice is stored in the first
sector of the QSPI flash. Firmware built with `APP_TYPE=BOOT_QSPI` cannot write there, so it
forgets the choice.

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
