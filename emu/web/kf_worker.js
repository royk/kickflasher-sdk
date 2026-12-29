/* Runs the Kickflasher WASM core off the page thread. */

import createKfModule from "./kf_emu.js?v=boot35";

const FRAMES = 48;
const BLOCK = FRAMES * 2;
const SAMPLE_RATE = 48000;
const BLOCK_MS = (FRAMES / SAMPLE_RATE) * 1000;
const LEAD_BLOCKS = 4;
const LIVE_FRAMES = 8192;    // ring of sound card input
const MAX_PENDING = 4800;    // never fall further behind the sound card
const LIVE_RMS = 0.01;
const MIDI_MARGIN = 6;       // ms for a MIDI message to get here, whatever the browser is doing

let Module = null;
let machine = 0;
let running = false;
let audioOn = false;
let inputOn = false;         // IN 1 and IN 2
let inPtr = 0;
let in3Ptr = 0;
let outPtr = 0;
let lastFrame = 0;
let lastAudio = 0;
let lastWall = 0;
let inputMode = "tone";
let toneHz = 220;
let tonePhase = 0;
let wavSamples = null;
let wavFrame = 0;            // shared by both WAV files, so they stay together
let soundCard = null;
let lastTick = -Infinity;
let pending = 0;             // frames the sound card is waiting for
let liveEnd = 0;
let cardFrame = 0;           // the last frame the sound card sent
let cardOrigin = null;       // when frame 0 would have arrived, in ms since 1970
let midiQueue = [];          // { bytes, time }, oldest first
let midiDelay = 0;           // ms
let midiPtr = 0;
let midiSeen = false;
let liveMap = { in1: 0, in2: 0, in3: 1 };
const live = new Float32Array(LIVE_FRAMES * 4);
let in3On = false;
let in3Mode = "tone";
let in3ToneHz = 110;
let in3TonePhase = 0;
let in3KickFrame = 0;
let in3WavSamples = null;
let paceOrigin = 0;
let pacedBlocks = 0;
let paceTimer = 0;
let peakIn1 = 0;
let peakIn2 = 0;
let peakIn3 = 0;

const pump = new MessageChannel();
pump.port1.onmessage = () => loop();

function heapU16(ptr, count) {
  return Module.HEAPU16.subarray(ptr >>> 1, (ptr >>> 1) + count);
}

function postFrame() {
  const fbPtr = Module._kf_framebuffer(machine);
  const fb = fbPtr ? heapU16(fbPtr, 320 * 240) : new Uint16Array(320 * 240);
  const leds = new Uint8Array(2 * 3);
  const ledPtr = Module._malloc(leds.length);
  Module._kf_leds(machine, ledPtr, leds.length);
  leds.set(Module.HEAPU8.subarray(ledPtr, ledPtr + leds.length));
  Module._free(ledPtr);
  const copy = fb.slice();
  self.postMessage({
    type: "frame",
    framebuffer: copy,
    leds,
    effect: Module._kf_effect_index(machine),
    audio: Module._kf_audio_callbacks(machine),
    pc: Module._kf_pc(machine) >>> 0,
  }, [copy.buffer]);
}

function stopReason() {
  const ptr = Module._kf_stop_reason(machine);
  return ptr ? Module.UTF8ToString(ptr) : "unknown";
}

function ensureBuffers() {
  if (inPtr) return;
  inPtr = Module._malloc(BLOCK * 4);
  in3Ptr = Module._malloc(FRAMES * 4);
  outPtr = Module._malloc(BLOCK * 4);
  midiPtr = Module._malloc(16);
}

function resetPace() {
  paceOrigin = performance.now();
  pacedBlocks = 0;
}

function blocksDue() {
  if (!paceOrigin) return LEAD_BLOCKS;
  const elapsed = performance.now() - paceOrigin;
  return Math.floor(elapsed / BLOCK_MS) + LEAD_BLOCKS;
}

// With audio on, the sound card asks for each block. Otherwise use the clock.
function soundCardRuns() {
  return audioOn && performance.now() - lastTick < 200;
}

function scheduleLoop() {
  if (!running) return;
  if (paceTimer) {
    clearTimeout(paceTimer);
    paceTimer = 0;
  }
  let wait = 100;
  if (soundCardRuns()) {
    paceOrigin = 0;
  } else {
    if (!paceOrigin) resetPace();
    if (pacedBlocks < blocksDue()) {
      pump.port2.postMessage(0);
      return;
    }
    const nextAt = paceOrigin + (pacedBlocks - LEAD_BLOCKS) * BLOCK_MS;
    wait = Math.min(8, Math.max(1, nextAt - performance.now()));
  }
  paceTimer = setTimeout(() => {
    paceTimer = 0;
    loop();
  }, wait);
}

function onSoundCard(event) {
  const { frames, samples } = event.data;
  if (!audioOn) return;
  lastTick = performance.now();
  for (let i = 0; i < frames; i++) {
    for (let c = 0; c < 4; c++) live[liveEnd * 4 + c] = samples ? samples[i * 4 + c] : 0;
    liveEnd = (liveEnd + 1) % LIVE_FRAMES;
  }
  cardFrame = event.data.end;
  // Messages from the sound card come in bursts. The earliest ones tell when a frame is due. Let
  // that slip slowly, because the two clocks differ.
  const origin = performance.timeOrigin + lastTick - cardFrame / 48;
  if (cardOrigin === null || Math.abs(origin - cardOrigin) > 100) cardOrigin = origin;
  else cardOrigin = Math.min(origin, cardOrigin + frames * 2e-6);
  pending += frames;
  if (pending > MAX_PENDING) pending = frames;
  while (running && pending >= FRAMES) {
    if (!runBlock()) return;
    pending -= FRAMES;
  }
  if (running) report();
}

function liveSample(i, channel) {
  return live[((liveEnd - pending + i + LIVE_FRAMES) % LIVE_FRAMES) * 4 + channel];
}

function advanceWavs() {
  const main = inputMode === "wav" && wavSamples ? wavSamples.length / 2 : 0;
  const side = in3Mode === "wav" && in3WavSamples ? in3WavSamples.length : 0;
  wavFrame += FRAMES;
  // The shorter file loops. When the longer one ends, both start again.
  const longest = Math.max(main, side);
  if (longest && wavFrame >= longest) wavFrame %= longest;
}

function rms(sumSq, count) {
  return count ? Math.sqrt(sumSq / count) : 0;
}

function fillInput() {
  const dest = Module.HEAPF32.subarray(inPtr >>> 2, (inPtr >>> 2) + BLOCK);
  dest.fill(0);
  if (!audioOn || !inputOn) return;
  if (inputMode === "tone") {
    const step = 2 * Math.PI * toneHz / SAMPLE_RATE;
    for (let i = 0; i < FRAMES; i++) {
      const sample = 0.2 * Math.sin(tonePhase);
      dest[i * 2] = sample;
      dest[i * 2 + 1] = sample;
      tonePhase += step;
    }
  } else if (inputMode === "wav" && wavSamples) {
    const count = wavSamples.length / 2;
    for (let i = 0; i < FRAMES; i++) {
      const at = (wavFrame + i) % count;
      dest[i * 2] = wavSamples[at * 2];
      dest[i * 2 + 1] = wavSamples[at * 2 + 1];
    }
  } else if (inputMode === "live") {
    for (let i = 0; i < FRAMES; i++) {
      dest[i * 2] = liveSample(i, liveMap.in1);
      dest[i * 2 + 1] = liveSample(i, liveMap.in2);
    }
  }
  let sq1 = 0;
  let sq2 = 0;
  for (let i = 0; i < FRAMES; i++) {
    const left = dest[i * 2];
    const right = dest[i * 2 + 1];
    sq1 += left * left;
    sq2 += right * right;
  }
  peakIn1 = Math.max(peakIn1, rms(sq1, FRAMES));
  peakIn2 = Math.max(peakIn2, rms(sq2, FRAMES));
}

function fillSidechain() {
  const dest = Module.HEAPF32.subarray(in3Ptr >>> 2, (in3Ptr >>> 2) + FRAMES);
  dest.fill(0);
  if (!in3On) {
    peakIn3 = Math.max(peakIn3, 0);
    return dest;
  }
  if (in3Mode === "tone") {
    const step = 2 * Math.PI * in3ToneHz / SAMPLE_RATE;
    for (let i = 0; i < FRAMES; i++) {
      dest[i] = 0.2 * Math.sin(in3TonePhase);
      in3TonePhase += step;
    }
  } else if (in3Mode === "kick") {
    // A sine that falls from about 170 to 50 Hz and fades out, every half second.
    for (let i = 0; i < FRAMES; i++) {
      const t = in3KickFrame / SAMPLE_RATE;
      const cycles = 50 * t + 3 * (1 - Math.exp(-40 * t));
      const fade = Math.min(1, (0.5 - t) / 0.02);
      dest[i] = 0.8 * fade * Math.exp(-14 * t) * Math.sin(2 * Math.PI * cycles);
      in3KickFrame = (in3KickFrame + 1) % (SAMPLE_RATE / 2);
    }
  } else if (in3Mode === "wav" && in3WavSamples) {
    for (let i = 0; i < FRAMES; i++) {
      dest[i] = in3WavSamples[(wavFrame + i) % in3WavSamples.length];
    }
  } else if (in3Mode === "live" && audioOn) {
    for (let i = 0; i < FRAMES; i++) dest[i] = liveSample(i, 2 + liveMap.in3);
  }
  let sq = 0;
  for (let i = 0; i < FRAMES; i++) sq += dest[i] * dest[i];
  peakIn3 = Math.max(peakIn3, rms(sq, FRAMES));
  return dest;
}

function postLevels() {
  self.postMessage({
    type: "levels",
    in1: peakIn1,
    in2: peakIn2,
    in3: peakIn3,
    live1: peakIn1 >= LIVE_RMS,
    live2: peakIn2 >= LIVE_RMS,
    live3: peakIn3 >= LIVE_RMS,
    midi: midiSeen,
  });
  midiSeen = false;
  peakIn1 = 0;
  peakIn2 = 0;
  peakIn3 = 0;
}

async function boot(bytes) {
  midiQueue = [];
  if (!Module) {
    Module = await createKfModule({
      locateFile: (path) => new URL(path + "?v=boot35", import.meta.url).href,
    });
  }
  if (machine) {
    Module._kf_destroy(machine);
    machine = 0;
  }
  machine = Module._kf_create();
  if (!machine) throw new Error("failed to create machine");

  const ptr = Module._malloc(bytes.length);
  Module.HEAPU8.set(bytes, ptr);
  const loaded = Module._kf_load(machine, ptr, bytes.length);
  Module._free(ptr);
  if (loaded !== 0) throw new Error("load failed: " + stopReason());

  self.postMessage({ type: "status", text: "booting firmware" });
  const t0 = performance.now();
  if (Module._kf_boot(machine) !== 0) throw new Error("boot failed: " + stopReason());
  const bootMs = performance.now() - t0;
  ensureBuffers();
  postFrame();
  self.postMessage({ type: "booted", bootMs });
  running = true;
  lastAudio = Module._kf_audio_callbacks(machine);
  lastWall = performance.now();
  lastFrame = lastWall;
  resetPace();
  loop();
}

function fail() {
  running = false;
  // Update mode stops the audio, draws its screen and restarts into the bootloader.
  const reason = stopReason();
  for (let i = 0; i < 50 && !Module._kf_update_mode?.(machine); i++) {
    if (Module._kf_run_idle(machine, 20000) !== 0) break;
  }
  postFrame();
  const updating = Module._kf_update_mode?.(machine);
  self.postMessage({ type: "error", text: updating ? "Update mode. Drop new firmware on the pedal." : reason });
  return false;
}

// Bytes that are due before the end of this block. Each message keeps its own place in time, so
// that the bursts do not turn into jitter.
function feedMidi() {
  const cardRuns = soundCardRuns() && cardOrigin !== null;
  const end = cardFrame - pending + FRAMES;
  while (midiQueue.length) {
    const { bytes, time } = midiQueue[0];
    if (cardRuns && (time + Math.max(MIDI_MARGIN, midiDelay) - cardOrigin) * 48 >= end) return;
    midiQueue.shift();
    midiSeen = true;
    Module.HEAPU8.set(bytes, midiPtr);
    Module._kf_midi_in(machine, midiPtr, bytes.length);
  }
}

function runBlock() {
  fillInput();
  fillSidechain();
  advanceWavs();
  if (Module._kf_audio_callbacks(machine) === 0) {
    return Module._kf_run_idle(machine, 1000) === 0 || fail();
  }
  Module._kf_set_sidechain(machine, in3Ptr, FRAMES);
  feedMidi();
  if (Module._kf_run_audio_block(machine, inPtr, outPtr, FRAMES) !== 0) return fail();
  if (audioOn && soundCard) {
    const samples = Module.HEAPF32.slice(outPtr >>> 2, (outPtr >>> 2) + BLOCK);
    soundCard.postMessage({ samples, end: cardFrame - pending + FRAMES }, [samples.buffer]);
  }
  return true;
}

function report() {
  const now = performance.now();
  const audio = Module._kf_audio_callbacks(machine);
  if (now - lastFrame >= 16) {
    postFrame();
    lastFrame = now;
  }
  if (now - lastWall >= 250) {
    const wall = now - lastWall;
    const advanced = audio - lastAudio;
    postLevels();
    self.postMessage({
      type: "speed",
      realtime: wall > 0 ? advanced / wall : 0,
      audio,
    });
    lastAudio = audio;
    lastWall = now;
  }
}

function loop() {
  if (!running || !machine) return;
  if (!soundCardRuns()) {
    if (!paceOrigin) resetPace();
    const t0 = performance.now();
    const due = blocksDue();
    let blocks = 0;
    while (blocks < 32 && pacedBlocks < due && performance.now() - t0 < 8) {
      if (!runBlock()) return;
      blocks++;
      pacedBlocks++;
    }
    report();
  }
  scheduleLoop();
}

self.onmessage = async (event) => {
  const msg = event.data;
  try {
    if (msg.type === "load") {
      running = false;
      if (paceTimer) {
        clearTimeout(paceTimer);
        paceTimer = 0;
      }
      await boot(new Uint8Array(msg.bytes));
    } else if (msg.type === "knob" && machine) {
      Module._kf_turn_knob(machine, msg.index, msg.counts);
    } else if (msg.type === "pot" && machine) {
      const { index, from, to, counts } = msg;
      if (!Module._kf_move_pot?.(machine, index, from, to)) Module._kf_turn_knob(machine, index, counts);
    } else if (msg.type === "knob-press" && machine) {
      Module._kf_press_knob(machine, msg.index, msg.pressed ? 1 : 0);
    } else if (msg.type === "button" && machine) {
      Module._kf_set_button(machine, msg.index, msg.pressed ? 1 : 0);
    } else if (msg.type === "footswitch" && machine) {
      Module._kf_set_footswitch(machine, msg.index, msg.pressed ? 1 : 0);
    } else if (msg.type === "audio") {
      audioOn = !!msg.on;
      pending = 0;
      lastTick = audioOn ? performance.now() : -Infinity;
      paceOrigin = 0;
      if (running) scheduleLoop();
    } else if (msg.type === "sound-card") {
      soundCard = msg.port;
      soundCard.onmessage = onSoundCard;
    } else if (msg.type === "live-map") {
      liveMap = msg.map;
    } else if (msg.type === "midi") {
      if (running && msg.bytes.length <= 16) midiQueue.push(msg);
    } else if (msg.type === "midi-delay") {
      midiDelay = msg.ms;
    } else if (msg.type === "rewind") {
      wavFrame = 0;
      in3KickFrame = 0;
    } else if (msg.type === "input-on") {
      inputOn = !!msg.on;
    } else if (msg.type === "input") {
      inputMode = msg.mode || "silence";
      if (msg.toneHz) toneHz = msg.toneHz;
    } else if (msg.type === "wav") {
      wavSamples = new Float32Array(msg.samples);
      inputMode = "wav";
    } else if (msg.type === "in3") {
      in3On = !!msg.on;
      if (msg.mode) in3Mode = msg.mode;
      if (msg.toneHz) in3ToneHz = msg.toneHz;
    } else if (msg.type === "in3-wav") {
      in3WavSamples = new Float32Array(msg.samples);
      in3Mode = "wav";
    }
  } catch (err) {
    running = false;
    self.postMessage({ type: "error", text: String(err && err.message ? err.message : err) });
  }
};
