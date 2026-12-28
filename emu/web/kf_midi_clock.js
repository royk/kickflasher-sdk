// MIDI clock from a MIDI input of this computer to the MIDI IN jack of the pedal.
const WANTED = new Set([0xf2, 0xf8, 0xfa, 0xfb, 0xfc]); // position, tick, start, continue, stop

/**
 * handlers: { ports(names, chosen), message(bytes, time) }. `time` is in ms since 1970, so that the
 * worker can compare it with its own clock.
 * Returns { choose(name) }: the name of an input, or "" for none.
 */
export async function openMidiClock(handlers) {
  if (!navigator.requestMIDIAccess) throw new Error("This browser has no Web MIDI. Use Chrome.");
  const midi = await navigator.requestMIDIAccess();
  let wanted = "";
  let input = null;

  const receive = (event) => {
    if (WANTED.has(event.data[0])) {
      handlers.message(event.data.slice(), performance.timeOrigin + event.timeStamp);
    }
  };
  const update = () => {
    const ports = [...midi.inputs.values()].filter((port) => port.state === "connected");
    const found = ports.find((port) => port.name === wanted) || null;
    if (found !== input) {
      if (input) input.removeEventListener("midimessage", receive);
      input = found;
      if (input) input.addEventListener("midimessage", receive);
    }
    handlers.ports(ports.map((port) => port.name), wanted);
  };
  midi.addEventListener("statechange", update);
  update();
  return {
    choose(name) {
      wanted = name;
      update();
    },
  };
}
