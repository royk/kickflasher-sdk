#pragma once
// Per-block musical time supplied by the platform adapter.
// Plugin: derived from the host transport. Daisy: derived from external MIDI clock.

namespace sl {

struct ProcessContext {
    // Transport running with a valid tempo. When false, all looper activity stops.
    bool playing = false;

    double bpm = 120.0;           // quarter notes per minute
    double quartersPerBar = 4.0;  // e.g. 4/4 -> 4, 6/8 -> 3

    // Musical position of the block's first sample, in bars since song start (0-based).
    // All grids (bars, 1/16, 1/3, ...) are aligned to integer values of this.
    double barPos = 0.0;
};

}  // namespace sl
