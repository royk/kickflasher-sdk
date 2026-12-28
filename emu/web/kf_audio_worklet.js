/* Connects the sound card to the emulator worker. Every render quantum sends the
   inputs to the worker, which computes exactly that much audio and sends it back.
   The sound card is the only clock, so the delay stays constant.

   Input 0 feeds IN 1 and IN 2, input 1 feeds IN 3. Both are taken as pairs. */

const WINDOW = 12000;     // frames between checks of the delay
const SLACK = 192;        // surplus to tolerate before skipping ahead
const PULSE_LEVEL = 0.5;
const PULSE_WAIT = 14400; // silence before the test pulse
const PULSE_LIMIT = 48000;

class KfAudioProcessor extends AudioWorkletProcessor {
  constructor() {
    super();
    this.emulator = null;
    this.queue = [];
    this.offset = 0;    // frames already played of queue[0]
    this.fill = 0;      // frames in the queue
    this.margin = 1152; // frames to keep in reserve
    this.live = false;
    this.sent = 0;      // input frames sent to the emulator
    this.answered = 0;  // the last of them that is in its output
    this.settle();
    this.missing = 0;
    this.test = null;
    this.port.onmessage = (event) => {
      const msg = event.data;
      if (msg.type === "connect") {
        this.emulator = msg.port;
        this.emulator.onmessage = (ev) => {
          this.queue.push(ev.data.samples);
          this.fill += ev.data.samples.length / 2;
          this.answered = ev.data.end;
        };
      } else if (msg.type === "config") {
        this.margin = msg.margin;
        this.live = msg.live;
        this.settle();
      } else if (msg.type === "measure") {
        this.test = { at: -PULSE_WAIT, noise: 0 };
      }
    };
  }

  settle() {
    this.lowest = Infinity;
    this.seen = 0;
    this.adjust = true;
  }

  sendInputs(inputs, frames) {
    let samples = null;
    if (this.live) {
      samples = new Float32Array(frames * 4);
      for (let pair = 0; pair < 2; pair++) {
        const left = inputs[pair] && inputs[pair][0];
        if (!left) continue;
        const right = inputs[pair][1] || left;
        for (let i = 0; i < frames; i++) {
          samples[i * 4 + pair * 2] = left[i];
          samples[i * 4 + pair * 2 + 1] = right[i];
        }
      }
    }
    this.sent += frames;
    this.emulator.postMessage({ frames, samples, end: this.sent }, samples ? [samples.buffer] : []);
  }

  skip(frames) {
    this.fill -= frames;
    this.offset += frames;
    while (this.queue.length && this.offset >= this.queue[0].length / 2) {
      this.offset -= this.queue[0].length / 2;
      this.queue.shift();
    }
  }

  // A late block leaves a gap and then a surplus. Trim it, or the delay would stay.
  regulate(frames) {
    this.lowest = Math.min(this.lowest, this.fill);
    this.seen += frames;
    if (this.seen < WINDOW) return;
    if (this.lowest > this.margin + SLACK) {
      this.skip(this.lowest - this.margin);
    } else if (this.adjust && this.lowest < this.margin) {
      const pad = new Float32Array((this.margin - this.lowest) * 2);
      this.queue.push(pad);
      this.fill += pad.length / 2;
    }
    this.port.postMessage({
      type: "stats",
      delay: this.sent - this.answered + this.fill,
      missing: this.missing,
    });
    this.adjust = this.missing > 0;
    this.missing = 0;
    this.lowest = Infinity;
    this.seen = 0;
  }

  // Plays a pulse and times its return through a cable, without the emulator.
  measure(inputs, left, right) {
    const input = inputs[0] && inputs[0][0];
    const other = inputs[0] && (inputs[0][1] || input);
    left.fill(0);
    right.fill(0);
    for (let i = 0; i < left.length; i++) {
      const t = this.test.at++;
      if (t >= 0 && t < 48) left[i] = right[i] = PULSE_LEVEL;
      const level = input ? Math.max(Math.abs(input[i]), Math.abs(other[i])) : 0;
      if (t < 0) {
        if (t > -PULSE_WAIT / 2) this.test.noise = Math.max(this.test.noise, level);
      } else if (level > Math.max(0.02, this.test.noise * 4) || t > PULSE_LIMIT) {
        this.port.postMessage({ type: "measured", frames: t > PULSE_LIMIT ? null : t });
        this.test = null;
        return;
      }
    }
  }

  process(inputs, outputs) {
    const left = outputs[0][0];
    const right = outputs[0][1] || left;
    if (!this.emulator) return true;
    this.sendInputs(inputs, left.length);

    let done = 0;
    while (done < left.length && this.queue.length) {
      const block = this.queue[0];
      const count = Math.min(left.length - done, block.length / 2 - this.offset);
      for (let i = 0; i < count; i++) {
        left[done + i] = block[(this.offset + i) * 2];
        right[done + i] = block[(this.offset + i) * 2 + 1];
      }
      done += count;
      this.skip(count);
    }
    this.missing += left.length - done;
    this.regulate(left.length);
    if (this.test) this.measure(inputs, left, right);
    return true;
  }
}

registerProcessor("kf-audio", KfAudioProcessor);
