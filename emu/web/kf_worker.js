/* Runs the Kickflasher WASM core off the page thread. */

import createKfModule from "./kf_emu.js?v=knob1";

const FRAMES = 48;
const BLOCK = FRAMES * 2;

let Module = null;
let machine = 0;
let running = false;
let audioOn = false;
let inPtr = 0;
let outPtr = 0;
let lastFrame = 0;
let lastAudio = 0;
let lastWall = 0;

const pump = new MessageChannel();
pump.port1.onmessage = () => loop();

function heapU16(ptr, count) {
  return Module.HEAPU16.subarray(ptr >>> 1, (ptr >>> 1) + count);
}

function postFrame() {
  const fbPtr = Module._kf_framebuffer(machine);
  const fb = fbPtr ? heapU16(fbPtr, 320 * 240) : new Uint16Array(320 * 240);
  const leds = new Uint8Array(24 * 3);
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
  outPtr = Module._malloc(BLOCK * 4);
}

async function boot(bytes) {
  if (!Module) Module = await createKfModule();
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
  loop();
}

function loop() {
  if (!running || !machine) return;
  ensureBuffers();
  Module.HEAPF32.fill(0, inPtr >>> 2, (inPtr >>> 2) + BLOCK);

  const t0 = performance.now();
  let blocks = 0;
  while (blocks < 32 && performance.now() - t0 < 8) {
    if (Module._kf_run_audio_block(machine, inPtr, outPtr, FRAMES) !== 0) {
      running = false;
      self.postMessage({ type: "error", text: stopReason() });
      return;
    }
    if (audioOn) {
      const samples = Module.HEAPF32.slice(outPtr >>> 2, (outPtr >>> 2) + BLOCK);
      self.postMessage({ type: "audio", samples }, [samples.buffer]);
    }
    blocks++;
  }

  const now = performance.now();
  const audio = Module._kf_audio_callbacks(machine);
  if (now - lastFrame >= 16) {
    postFrame();
    lastFrame = now;
  }
  if (now - lastWall >= 250) {
    const wall = now - lastWall;
    const advanced = audio - lastAudio;
    self.postMessage({
      type: "speed",
      realtime: wall > 0 ? advanced / wall : 0,
      audio,
    });
    lastAudio = audio;
    lastWall = now;
  }
  pump.port2.postMessage(0);
}

self.onmessage = async (event) => {
  const msg = event.data;
  try {
    if (msg.type === "load") {
      running = false;
      await boot(new Uint8Array(msg.bytes));
    } else if (msg.type === "knob" && machine) {
      Module._kf_set_knob(machine, msg.index, msg.value);
    } else if (msg.type === "button" && machine) {
      Module._kf_set_button(machine, msg.index, msg.pressed ? 1 : 0);
    } else if (msg.type === "footswitch" && machine) {
      Module._kf_set_footswitch(machine, msg.index, msg.pressed ? 1 : 0);
    } else if (msg.type === "audio") {
      audioOn = !!msg.on;
    }
  } catch (err) {
    running = false;
    self.postMessage({ type: "error", text: String(err && err.message ? err.message : err) });
  }
};
