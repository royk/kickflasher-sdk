// Knobs and footswitches from examples/HothouseController, over Web MIDI.
const KNOB_CC = 16;
const FOOT_CC = 80;
const KNOB_COUNTS = 240; // from one end to the other. A slow turn of the emulated knob needs as many

/**
 * handlers: { knob(index, counts), foot(index, pressed), connection(connected) }.
 * Its knobs have ends and those of the pedal do not, so only their movement counts. Arriving
 * at an end takes the value all the way, or part of the range could be out of reach.
 * Returns { leds(left, right) }, which takes 0..1.
 */
export async function connectHothouse(handlers) {
  if (!navigator.requestMIDIAccess) throw new Error("This browser has no Web MIDI. Use Chrome.");
  const midi = await navigator.requestMIDIAccess();
  const isDaisy = (port) => /daisy/i.test(port.name || "") && port.state === "connected";
  let input = null;
  let output = null;
  const upper = [0, 0, 0, 0];
  let knobs = [];
  let feet = [false, false];
  let shown = [];

  // The pedal repeats its whole state. Only pass on changes, so that the controls
  // on the page still work with the mouse.
  const receive = ({ data: [status, cc, value] }) => {
    if (status !== 0xb0) return;
    const foot = cc - FOOT_CC;
    if (foot === 0 || foot === 1) {
      const pressed = value >= 64;
      if (feet[foot] !== pressed) {
        feet[foot] = pressed;
        handlers.foot(foot, pressed);
      }
    } else if (cc >= KNOB_CC && cc < KNOB_CC + 4) {
      upper[cc - KNOB_CC] = value;
    } else if (cc >= KNOB_CC + 32 && cc < KNOB_CC + 36) {
      const index = cc - KNOB_CC - 32;
      const position = ((upper[index] << 7) | value) / 16383;
      if (knobs[index] !== position) {
        const from = knobs[index];
        knobs[index] = position;
        if (from === undefined) return; // just connected
        const atEnd = position === 0 || position === 1;
        handlers.knob(index, atEnd ? (position ? KNOB_COUNTS : -KNOB_COUNTS) : (position - from) * KNOB_COUNTS);
      }
    }
  };

  const update = () => {
    const found = [...midi.inputs.values()].find(isDaisy) || null;
    output = [...midi.outputs.values()].find(isDaisy) || null;
    if (found === input) return;
    if (input) input.onmidimessage = null;
    input = found;
    shown = [];
    knobs = [];
    feet.forEach((pressed, index) => pressed && handlers.foot(index, false));
    feet = [false, false];
    if (input) input.onmidimessage = receive;
    handlers.connection(!!input);
  };
  midi.onstatechange = update;
  update();
  if (!input) handlers.connection(false);

  return {
    leds(...levels) {
      if (!output || output.state !== "connected") return;
      levels.forEach((level, index) => {
        const value = Math.round(Math.min(1, level) * 15) * 8;
        if (shown[index] === value) return;
        shown[index] = value;
        output.send([0xb0, FOOT_CC + index, value]);
      });
    },
  };
}
