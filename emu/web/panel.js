const screen = document.getElementById("screen");
const ctx = screen.getContext("2d");
const statusEl = document.getElementById("status");
const ledsEl = document.getElementById("leds");
const worker = new Worker(new URL("./kf_worker.js?v=boot6", import.meta.url), { type: "module" });

const knobNames = ["Knob 1", "Knob 2", "Knob 3", "Knob 4"];
const buttonNames = ["Button 1", "Button 2", "Button 3", "Button 4"];
const footNames = ["Footswitch 1", "Footswitch 2"];
const knobDefaults = [0.35, 0.70, 1.00, 0.80];

let audioCtx = null;
let audioNode = null;
let micNode = null;
let micStream = null;
let audioCallbacks = 0;

for (let i = 0; i < 24; i++) ledsEl.appendChild(document.createElement("span"));

knobNames.forEach((name, index) => {
  const label = document.createElement("label");
  label.textContent = name;
  const input = document.createElement("input");
  input.type = "range";
  input.min = "0";
  input.max = "1";
  input.step = "0.01";
  input.value = String(knobDefaults[index]);
  input.addEventListener("input", () => {
    worker.postMessage({ type: "knob", index, value: Number(input.value) });
  });
  label.appendChild(input);
  document.getElementById("knobs").appendChild(label);
});

function holdButton(parent, name, send) {
  const button = document.createElement("button");
  button.type = "button";
  button.textContent = name;
  let releaseAt = 0;
  const set = (pressed) => {
    button.classList.toggle("held", pressed);
    send(pressed);
  };
  button.addEventListener("pointerdown", (event) => {
    releaseAt = 0;
    set(true);
    try { button.setPointerCapture(event.pointerId); } catch (_err) {}
  });
  const release = () => {
    // A full ST7789 refresh makes the emulated UI loop slow, so debounce
    // needs a long hold even if the pointer comes up immediately.
    releaseAt = performance.now() + 2000;
  };
  button.addEventListener("pointerup", release);
  button.addEventListener("pointercancel", release);
  button.releaseIfReady = () => {
    if (releaseAt && performance.now() >= releaseAt) {
      releaseAt = 0;
      set(false);
    }
  };
  parent.appendChild(button);
}

buttonNames.forEach((name, index) => {
  holdButton(document.getElementById("buttons"), name, (pressed) => {
    worker.postMessage({ type: "button", index, pressed });
  });
});
footNames.forEach((name, index) => {
  holdButton(document.getElementById("feet"), name, (pressed) => {
    worker.postMessage({ type: "footswitch", index, pressed });
  });
});

function setStatus(text) {
  statusEl.textContent = text;
}

function drawFrame(framebuffer, leds) {
  const image = ctx.createImageData(320, 240);
  for (let i = 0; i < framebuffer.length; i++) {
    const pix = framebuffer[i];
    const o = i * 4;
    image.data[o] = ((pix >> 11) & 0x1f) * 255 / 31;
    image.data[o + 1] = ((pix >> 5) & 0x3f) * 255 / 63;
    image.data[o + 2] = (pix & 0x1f) * 255 / 31;
    image.data[o + 3] = 255;
  }
  ctx.putImageData(image, 0, 0);
  [...ledsEl.children].forEach((dot, i) => {
    const r = leds[i * 3] || 0;
    const g = leds[i * 3 + 1] || 0;
    const b = leds[i * 3 + 2] || 0;
    dot.style.background = `rgb(${r},${g},${b})`;
  });
}

async function loadBytes(bytes, label) {
  setStatus("Loading " + label);
  worker.postMessage({ type: "load", bytes }, [bytes.buffer]);
}

async function loadStock() {
  setStatus("Fetching stock firmware");
  const response = await fetch("../../firmware/build/Kickflasher.bin");
  if (!response.ok) {
    setStatus("Could not fetch stock firmware. Drop a .bin instead.");
    return;
  }
  const bytes = new Uint8Array(await response.arrayBuffer());
  await loadBytes(bytes, "stock firmware");
}

async function ensureAudio() {
  if (!audioCtx) {
    audioCtx = new AudioContext({ sampleRate: 48000 });
    await audioCtx.audioWorklet.addModule("./kf_audio_worklet.js?v=boot6");
    audioNode = new AudioWorkletNode(audioCtx, "kf-audio", { outputChannelCount: [2] });
    audioNode.connect(audioCtx.destination);
  }
  await audioCtx.resume();
}

function stopMic() {
  if (micNode) {
    micNode.disconnect();
    micNode.onaudioprocess = null;
    micNode = null;
  }
  if (micStream) {
    micStream.getTracks().forEach((track) => track.stop());
    micStream = null;
  }
}

document.getElementById("load-stock").addEventListener("click", () => {
  loadStock().catch((err) => setStatus(String(err)));
});

document.getElementById("audio").addEventListener("click", async () => {
  await ensureAudio();
  worker.postMessage({ type: "audio", on: true });
  setStatus("Audio started");
});

document.getElementById("input-mode").addEventListener("change", async (event) => {
  const mode = event.target.value;
  stopMic();
  if (mode === "wav") {
    document.getElementById("wav-file").click();
    return;
  }
  if (mode === "mic") {
    try {
      await ensureAudio();
      micStream = await navigator.mediaDevices.getUserMedia({ audio: true, video: false });
      const source = audioCtx.createMediaStreamSource(micStream);
      micNode = audioCtx.createScriptProcessor(1024, 2, 2);
      micNode.onaudioprocess = (ev) => {
        const left = ev.inputBuffer.getChannelData(0);
        const right = ev.inputBuffer.numberOfChannels > 1 ? ev.inputBuffer.getChannelData(1) : left;
        const samples = new Float32Array(left.length * 2);
        for (let i = 0; i < left.length; i++) {
          samples[i * 2] = left[i];
          samples[i * 2 + 1] = right[i];
        }
        worker.postMessage({ type: "mic", samples }, [samples.buffer]);
      };
      source.connect(micNode);
      micNode.connect(audioCtx.destination);
      worker.postMessage({ type: "input", mode: "mic" });
      setStatus("Mic input");
    } catch (err) {
      event.target.value = "tone";
      worker.postMessage({ type: "input", mode: "tone", toneHz: 220 });
      setStatus(String(err));
    }
    return;
  }
  worker.postMessage({ type: "input", mode, toneHz: 220 });
  setStatus(mode === "tone" ? "220 Hz test tone" : "Silent input");
});

document.getElementById("wav-file").addEventListener("change", async (event) => {
  const file = event.target.files[0];
  if (!file) return;
  await ensureAudio();
  const raw = await file.arrayBuffer();
  const decoded = await audioCtx.decodeAudioData(raw.slice(0));
  const frames = decoded.length;
  const left = decoded.getChannelData(0);
  const right = decoded.numberOfChannels > 1 ? decoded.getChannelData(1) : left;
  const ratio = decoded.sampleRate / 48000;
  const outFrames = Math.max(1, Math.round(frames / ratio));
  const resampled = new Float32Array(outFrames * 2);
  for (let i = 0; i < outFrames; i++) {
    const src = Math.min(frames - 1, i * ratio);
    const i0 = Math.floor(src);
    const i1 = Math.min(frames - 1, i0 + 1);
    const frac = src - i0;
    resampled[i * 2] = left[i0] + (left[i1] - left[i0]) * frac;
    resampled[i * 2 + 1] = right[i0] + (right[i1] - right[i0]) * frac;
  }
  worker.postMessage({ type: "wav", samples: resampled }, [resampled.buffer]);
  setStatus("WAV input: " + file.name);
});

const drop = document.getElementById("drop");
drop.addEventListener("dragover", (event) => event.preventDefault());
drop.addEventListener("drop", async (event) => {
  event.preventDefault();
  const file = event.dataTransfer.files[0];
  if (!file) return;
  const bytes = new Uint8Array(await file.arrayBuffer());
  await loadBytes(bytes, file.name);
});

worker.onmessage = (event) => {
  const msg = event.data;
  if (msg.type === "status") setStatus(msg.text);
  else if (msg.type === "booted") setStatus("Booted in " + (msg.bootMs / 1000).toFixed(1) + " s");
  else if (msg.type === "frame") {
    audioCallbacks = msg.audio;
    drawFrame(msg.framebuffer, msg.leds);
    document.querySelectorAll("#buttons button, #feet button").forEach((button) => {
      if (button.releaseIfReady) button.releaseIfReady();
    });
  }
  else if (msg.type === "speed") {
    if (msg.audio != null) audioCallbacks = msg.audio;
    if (msg.realtime != null) statusEl.dataset.speed = msg.realtime.toFixed(2);
    document.querySelectorAll("#buttons button, #feet button").forEach((button) => {
      if (button.releaseIfReady) button.releaseIfReady();
    });
  } else if (msg.type === "audio" && audioNode) {
    audioNode.port.postMessage(msg.samples);
  } else if (msg.type === "error") setStatus(msg.text);
};

worker.postMessage({ type: "input", mode: "tone", toneHz: 220 });
loadStock().catch((err) => setStatus(String(err)));
