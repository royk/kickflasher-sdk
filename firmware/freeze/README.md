# Scrambled Freeze engine

Copied from `core/` of scrambled-loops-vst, commit 772bca5. The behaviour is specified in
that repository's `docs/SPEC.md`.

Nine changes:

- `Engine` fades Dry In over 5 ms. Switching it in one sample recorded a click into the
  loop. Tests that expect it to switch in one sample fail because of this.
- `EngineStatus` has `dryGain` and `frozenGain`, for the screen.
- `Freezer::followGrid` keeps a frozen loop on the bars of an external clock, which never
  runs at exactly our sample rate.
- `Engine::init` does not use `memset`, which is slow on the pedal.
- No 64-bit divisions or library sines for every sample.
- `Freezer` copies a capture once per block, not once per sample.
- A capture holds nothing from before `Freezer::reset`: that part is silence.
- `Transition` has a 1 bar choice, whose released tail never outlasts the bar.
- A Dancefloor release is an equal-power fade over the beat. The exponential one was down
  20 dB after a quarter of it, and sounded like a cut.
