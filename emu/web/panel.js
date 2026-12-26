const screen = document.getElementById("screen");
const ctx = screen.getContext("2d");
const statusEl = document.getElementById("status");
const ledsEl = document.getElementById("leds");
const worker = new Worker(new URL("./kf_worker.js?v=knob1", import.meta.url), { type: "module" });

const knobNames = ["Knob 1", "Knob 2", "Knob 3", "Knob 4"];
const buttonNames = ["Prev FX", "Next FX", "Prev page", "Next page"];
const footNames = ["Bypass", "Foot 2"];
const knobDefaults = [0.35, 0.70, 1.00, 0.80];

let audioCtx = null;
let audioNode = null;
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
  let releaseAfter = 0;
  const set = (pressed) => {
    button.classList.toggle("held", pressed);
    send(pressed);
  };
  button.addEventListener("pointerdown", (event) => {
    releaseAfter = 0;
    set(true);
    try { button.setPointerCapture(event.pointerId); } catch (_err) {}
  });
  const release = () => {
    // Debounce needs several firmware UI frames. Hold until enough audio
    // callbacks have run, even if the pointer comes up immediately.
    releaseAfter = audioCallbacks + 2800;
  };
  button.addEventListener("pointerup", release);
  button.addEventListener("pointercancel", release);
  button.releaseIfReady = () => {
    if (releaseAfter && audioCallbacks >= releaseAfter) {
      releaseAfter = 0;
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

document.getElementById("load-stock").addEventListener("click", () => {
  loadStock().catch((err) => setStatus(String(err)));
});

document.getElementById("audio").addEventListener("click", async () => {
  if (!audioCtx) {
    audioCtx = new AudioContext({ sampleRate: 48000 });
    await audioCtx.audioWorklet.addModule("./kf_audio_worklet.js");
    audioNode = new AudioWorkletNode(audioCtx, "kf-audio", { outputChannelCount: [2] });
    audioNode.connect(audioCtx.destination);
  }
  await audioCtx.resume();
  worker.postMessage({ type: "audio", on: true });
  setStatus("Audio started");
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

loadStock().catch((err) => setStatus(String(err)));
