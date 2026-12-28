const screen = document.getElementById("screen");
const ctx = screen.getContext("2d");
const statusEl = document.getElementById("status");
const worker = new Worker(new URL("./kf_worker.js?v=boot20", import.meta.url), { type: "module" });

const knobDefaults = [0.35, 0.70, 1.00, 0.80];
const defaultLabels = {
  firmware: "Kickflasher",
  knobs: ["K1", "K2", "K3", "K4"],
  buttons: ["", "", "", ""],
  feet: ["FS1", "FS2"],
};
const buttonLayout = [
  { parent: "btns-left", name: "FX previous" },
  { parent: "btns-left", name: "FX next" },
  { parent: "btns-right", name: "Page previous" },
  { parent: "btns-right", name: "Page next" },
];
const footLayout = [
  { name: "Footswitch 1", label: "FS1" },
  { name: "Footswitch 2", label: "FS2" },
];

const MIN_HOLD_MS = 450;

let audioCtx = null;
let audioNode = null;
let audioOn = false;
let emulatorDelay = null; // frames
let measuredFrames = null;
const captures = { main: null, side: null }; // { id, stream, source }
let audioCallbacks = 0;
let loadedBytes = null;
let loadedKind = "stock";
let loadedName = "Kickflasher.bin";
let labels = cloneLabels(defaultLabels);
let in3On = false;
const knobs = [];
const sideButtons = [];
const feet = [];

function setStatus(text) {
  statusEl.textContent = text;
}

function cloneLabels(src) {
  return {
    firmware: src.firmware || defaultLabels.firmware,
    knobs: (src.knobs || defaultLabels.knobs).slice(0, 4).map((v, i) => v || defaultLabels.knobs[i]),
    buttons: (src.buttons || defaultLabels.buttons).slice(0, 4).map((v) => v || ""),
    feet: (src.feet || defaultLabels.feet).slice(0, 2).map((v, i) => v || defaultLabels.feet[i]),
  };
}

function knobRotation(value) {
  return `${-135 + value * 270}deg`;
}

function applyLabels(next) {
  labels = cloneLabels(next);
  document.getElementById("fw-name").textContent = labels.firmware;
  document.getElementById("label-fw").value = labels.firmware;
  labels.knobs.forEach((name, index) => {
    document.getElementById("label-k" + (index + 1)).value = name;
    const knob = knobs[index];
    if (!knob) return;
    knob.querySelector(".knob-label").textContent = name;
    knob.setAttribute("aria-label", name || ("Knob " + (index + 1)));
  });
  labels.buttons.forEach((name, index) => {
    document.getElementById("label-b" + (index + 1)).value = name;
    const button = sideButtons[index];
    if (!button) return;
    let caption = button.querySelector("span");
    if (name) {
      if (!caption) {
        caption = document.createElement("span");
        button.appendChild(caption);
      }
      caption.textContent = name;
    } else if (caption) {
      caption.remove();
    }
    button.setAttribute("aria-label", name || buttonLayout[index].name);
  });
  labels.feet.forEach((name, index) => {
    document.getElementById("label-fs" + (index + 1)).value = name;
    const foot = feet[index];
    if (!foot) return;
    foot.querySelector(".foot-label").textContent = name;
    foot.setAttribute("aria-label", name || footLayout[index].name);
  });
}

function readLabelForm() {
  return {
    firmware: document.getElementById("label-fw").value.trim() || defaultLabels.firmware,
    knobs: [1, 2, 3, 4].map((n) => document.getElementById("label-k" + n).value.trim() || defaultLabels.knobs[n - 1]),
    buttons: [1, 2, 3, 4].map((n) => document.getElementById("label-b" + n).value.trim()),
    feet: [1, 2].map((n) => document.getElementById("label-fs" + n).value.trim() || defaultLabels.feet[n - 1]),
  };
}

defaultLabels.knobs.forEach((name, index) => {
  const knob = document.createElement("button");
  knob.type = "button";
  knob.className = "knob";
  knob.setAttribute("aria-label", "Knob " + (index + 1));
  knob.innerHTML = `<span class="knob-dial"><span class="knob-mark"></span></span><span class="knob-label">${name}</span>`;
  const mark = knob.querySelector(".knob-mark");
  let value = knobDefaults[index];
  const send = () => {
    worker.postMessage({ type: "knob", index, value });
    mark.style.transform = `translateX(-50%) rotate(${knobRotation(value)})`;
    knob.setAttribute("aria-valuenow", String(Math.round(value * 100)));
  };
  knob.setAttribute("role", "slider");
  knob.setAttribute("aria-valuemin", "0");
  knob.setAttribute("aria-valuemax", "100");
  send();

  let dragging = false;
  let lastY = 0;
  knob.addEventListener("pointerdown", (event) => {
    dragging = true;
    lastY = event.clientY;
    try { knob.setPointerCapture(event.pointerId); } catch (_err) {}
  });
  knob.addEventListener("pointermove", (event) => {
    if (!dragging) return;
    const dy = lastY - event.clientY;
    lastY = event.clientY;
    value = Math.min(1, Math.max(0, value + dy / 180));
    send();
  });
  const stop = () => { dragging = false; };
  knob.addEventListener("pointerup", stop);
  knob.addEventListener("pointercancel", stop);
  knob.addEventListener("wheel", (event) => {
    event.preventDefault();
    value = Math.min(1, Math.max(0, value + (event.deltaY < 0 ? 0.03 : -0.03)));
    send();
  }, { passive: false });
  document.getElementById("knobs").appendChild(knob);
  knobs.push(knob);
});

function bindMomentary(parent, spec, send) {
  const button = document.createElement("button");
  button.type = "button";
  button.className = "side-btn";
  button.setAttribute("aria-label", spec.name);
  button.innerHTML = `<i></i>`;
  let pressedAt = 0;
  let releaseTimer = 0;
  const set = (pressed) => {
    button.classList.toggle("held", pressed);
    send(pressed);
  };
  const release = () => {
    const wait = Math.max(0, MIN_HOLD_MS - (performance.now() - pressedAt));
    clearTimeout(releaseTimer);
    releaseTimer = setTimeout(() => set(false), wait);
  };
  button.addEventListener("pointerdown", (event) => {
    event.preventDefault();
    clearTimeout(releaseTimer);
    pressedAt = performance.now();
    set(true);
    try { button.setPointerCapture(event.pointerId); } catch (_err) {}
  });
  button.addEventListener("pointerup", release);
  button.addEventListener("pointercancel", release);
  parent.appendChild(button);
  return button;
}

buttonLayout.forEach((spec, index) => {
  sideButtons.push(bindMomentary(document.getElementById(spec.parent), spec, (pressed) => {
    worker.postMessage({ type: "button", index, pressed });
  }));
});

footLayout.forEach((spec, index) => {
  const foot = document.createElement("button");
  foot.type = "button";
  foot.className = "foot";
  foot.dataset.foot = String(index);
  foot.setAttribute("aria-label", spec.name);
  foot.setAttribute("aria-pressed", "false");
  foot.innerHTML = `<span class="foot-ring"><span class="foot-cap"></span></span><span class="foot-label">${spec.label}</span>`;
  let latched = false;
  let busy = false;
  let queued = 0;
  const startPulse = () => {
    busy = true;
    worker.postMessage({ type: "footswitch", index, pressed: true });
    setTimeout(() => {
      worker.postMessage({ type: "footswitch", index, pressed: false });
      setTimeout(() => {
        busy = false;
        if (queued) {
          queued--;
          startPulse();
        }
      }, MIN_HOLD_MS);
    }, MIN_HOLD_MS);
  };
  foot.addEventListener("click", () => {
    latched = !latched;
    foot.classList.toggle("latched", latched);
    foot.setAttribute("aria-pressed", latched ? "true" : "false");
    if (busy) queued++;
    else startPulse();
  });
  document.getElementById("feet").appendChild(foot);
  feet.push(foot);
});

function ringColor(leds, offset) {
  let r = 0, g = 0, b = 0;
  for (let i = 0; i < 12; i++) {
    r += leds[(offset + i) * 3] || 0;
    g += leds[(offset + i) * 3 + 1] || 0;
    b += leds[(offset + i) * 3 + 2] || 0;
  }
  return [Math.round(r / 12), Math.round(g / 12), Math.round(b / 12)];
}

function paintRing(el, rgb) {
  const [r, g, b] = rgb;
  const lit = r + g + b > 12;
  if (!lit) {
    el.style.boxShadow = "";
    return;
  }
  el.style.boxShadow = `0 0 0 4px rgb(${r},${g},${b}), 0 0 18px rgba(${r},${g},${b},0.7)`;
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
  paintRing(document.querySelector('.foot[data-foot="0"] .foot-ring'), ringColor(leds, 0));
  paintRing(document.querySelector('.foot[data-foot="1"] .foot-ring'), ringColor(leds, 12));
}

function paintInputs(msg) {
  document.getElementById("jack-in1").classList.toggle("live", !!msg.live1);
  document.getElementById("jack-in2").classList.toggle("live", !!msg.live2);
  document.getElementById("jack-in3").classList.toggle("live", !!msg.live3);
}

async function loadBytes(bytes, label, kind, name) {
  loadedBytes = bytes;
  loadedKind = kind || "drop";
  loadedName = name || label;
  setStatus("Loading " + label);
  const copy = bytes.slice();
  worker.postMessage({ type: "load", bytes: copy }, [copy.buffer]);
}

async function loadStock(resetLabels) {
  setStatus("Fetching stock firmware");
  const response = await fetch("../../firmware/build/Kickflasher.bin");
  if (!response.ok) {
    setStatus("Could not fetch stock firmware. Drop a .bin instead.");
    return;
  }
  const bytes = new Uint8Array(await response.arrayBuffer());
  if (resetLabels) applyLabels(defaultLabels);
  await loadBytes(bytes, "stock firmware", "stock", "Kickflasher.bin");
}

const el = (id) => document.getElementById(id);

async function ensureAudio() {
  if (!audioCtx) {
    audioCtx = new AudioContext({ sampleRate: 48000, latencyHint: 0 });
    await audioCtx.audioWorklet.addModule("./kf_audio_worklet.js?v=boot20");
    audioNode = new AudioWorkletNode(audioCtx, "kf-audio", {
      numberOfInputs: 2,
      outputChannelCount: [2],
    });
    audioNode.port.onmessage = onSoundCardMessage;
    const link = new MessageChannel();
    worker.postMessage({ type: "sound-card", port: link.port1 }, [link.port1]);
    audioNode.port.postMessage({ type: "connect", port: link.port2 }, [link.port2]);
    audioNode.connect(audioCtx.destination);
    configureSoundCard();
    if (el("output-device").value) await chooseOutput();
  }
  await audioCtx.resume();
}

function usesInterface() {
  return el("input-mode").value === "live" || el("input-mode-in3").value === "live";
}

function configureSoundCard() {
  const live = usesInterface();
  el("live-main").hidden = el("input-mode").value !== "live";
  el("live-side").hidden = el("input-mode-in3").value !== "live";
  const pair = { both1: [0, 0], both2: [1, 1], stereo: [0, 1] }[el("main-channels").value];
  worker.postMessage({
    type: "live-map",
    map: { in1: pair[0], in2: pair[1], in3: Number(el("side-channel").value) },
  });
  if (!audioNode) return;
  // Only live playing needs a short delay. Otherwise prefer safety.
  const ms = live ? Number(el("reserve").value) : 24;
  audioNode.port.postMessage({ type: "config", live, margin: ms * 48 });
}

function onSoundCardMessage(event) {
  const msg = event.data;
  if (msg.type === "stats") {
    emulatorDelay = msg.delay;
    showDelay(msg.missing);
  } else if (msg.type === "measured") {
    measuredFrames = msg.frames;
    el("measure").disabled = false;
    setStatus(msg.frames === null
      ? "No pulse came back. Connect an output of the interface to the input used for IN 1."
      : "Measured. Remove the cable before you play.");
    showDelay(0);
  }
}

function showDelay(missing) {
  const live = captures.main || captures.side;
  if (!audioOn || !live || emulatorDelay === null) {
    el("delay").textContent = "";
    return;
  }
  const latency = live.stream.getAudioTracks()[0].getSettings().latency || 0;
  const card = measuredFrames !== null
    ? measuredFrames / 48
    : (latency + audioCtx.baseLatency + (audioCtx.outputLatency || 0)) * 1000;
  el("delay").textContent =
    (measuredFrames !== null ? "Measured delay: " : "Delay reported by the browser: about ")
    + Math.round(card + emulatorDelay / 48) + " ms from input to output."
    + (missing ? " Dropouts: choose a longer safety buffer." : "");
}

function releaseCapture(which) {
  const capture = captures[which];
  if (!capture) return;
  captures[which] = null;
  capture.source.disconnect(audioNode, 0, which === "main" ? 0 : 1);
  const other = captures[which === "main" ? "side" : "main"];
  if (!other || other.stream !== capture.stream) {
    capture.stream.getTracks().forEach((track) => track.stop());
  }
}

function openInterface(id) {
  return navigator.mediaDevices.getUserMedia({
    audio: {
      ...(id ? { deviceId: { exact: id } } : {}),
      // Meant for calls. They would mangle music.
      echoCancellation: false,
      noiseSuppression: false,
      autoGainControl: false,
      channelCount: { ideal: 2 },
      latency: { ideal: 0 },
    },
  });
}

async function connectCapture(which) {
  await ensureAudio();
  const select = el(which + "-device");
  const other = captures[which === "main" ? "side" : "main"];
  let capture = null;
  if (other && other.id === select.value) {
    capture = { ...other };
  } else {
    const stream = await openInterface(select.value);
    const track = stream.getAudioTracks()[0];
    track.onended = () => setStatus("The audio interface was disconnected");
    capture = {
      id: track.getSettings().deviceId || select.value,
      stream,
      source: audioCtx.createMediaStreamSource(stream),
    };
  }
  releaseCapture(which);
  capture.source.connect(audioNode, 0, which === "main" ? 0 : 1);
  captures[which] = capture;
  measuredFrames = null;
  await listDevices();
  select.value = capture.id;
  setStatus((which === "main" ? "IN 1 / IN 2" : "IN 3") + " from "
    + capture.stream.getAudioTracks()[0].label);
}

async function listDevices() {
  const devices = await navigator.mediaDevices.enumerateDevices();
  for (const [id, kind] of [
    ["main-device", "audioinput"], ["side-device", "audioinput"], ["output-device", "audiooutput"],
  ]) {
    const select = el(id);
    const before = select.value;
    const found = devices.filter((d) => d.kind === kind && d.deviceId && d.label);
    if (!found.length) continue;
    select.replaceChildren(...found.map((d) => new Option(d.label, d.deviceId)));
    const keep = found.some((d) => d.deviceId === before) ? before : "default";
    select.value = found.some((d) => d.deviceId === keep) ? keep : found[0].deviceId;
  }
}

async function chooseOutput() {
  if (!audioCtx) return;
  if (!audioCtx.setSinkId) throw new Error("This browser cannot choose the output. Use Chrome.");
  const id = el("output-device").value;
  await audioCtx.setSinkId(id === "default" ? "" : id);
  measuredFrames = null;
}

async function setAudio(on) {
  if (on) await ensureAudio();
  audioOn = on;
  worker.postMessage({ type: "audio", on });
  el("audio").textContent = on ? "Stop audio" : "Start audio";
  if (!on) el("delay").textContent = "";
}

function setIn3(on) {
  in3On = on;
  worker.postMessage({ type: "in3", on, mode: el("input-mode-in3").value, toneHz: 110 });
  el("audio-in3").textContent = on ? "Stop IN 3" : "Start IN 3";
}

async function decodeWav(file, stereo) {
  await ensureAudio();
  const raw = await file.arrayBuffer();
  const decoded = await audioCtx.decodeAudioData(raw.slice(0));
  const frames = decoded.length;
  const left = decoded.getChannelData(0);
  const right = decoded.numberOfChannels > 1 ? decoded.getChannelData(1) : left;
  const ratio = decoded.sampleRate / 48000;
  const outFrames = Math.max(1, Math.round(frames / ratio));
  if (stereo) {
    const resampled = new Float32Array(outFrames * 2);
    for (let i = 0; i < outFrames; i++) {
      const src = Math.min(frames - 1, i * ratio);
      const i0 = Math.floor(src);
      const i1 = Math.min(frames - 1, i0 + 1);
      const frac = src - i0;
      resampled[i * 2] = left[i0] + (left[i1] - left[i0]) * frac;
      resampled[i * 2 + 1] = right[i0] + (right[i1] - right[i0]) * frac;
    }
    return resampled;
  }
  const resampled = new Float32Array(outFrames);
  for (let i = 0; i < outFrames; i++) {
    const src = Math.min(frames - 1, i * ratio);
    const i0 = Math.floor(src);
    const i1 = Math.min(frames - 1, i0 + 1);
    const frac = src - i0;
    const l = left[i0] + (left[i1] - left[i0]) * frac;
    const r = right[i0] + (right[i1] - right[i0]) * frac;
    resampled[i] = 0.5 * (l + r);
  }
  return resampled;
}

function bytesToB64(bytes) {
  let binary = "";
  const chunk = 0x8000;
  for (let i = 0; i < bytes.length; i += chunk) {
    binary += String.fromCharCode.apply(null, bytes.subarray(i, i + chunk));
  }
  return btoa(binary);
}

function b64ToBytes(text) {
  const binary = atob(text);
  const out = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) out[i] = binary.charCodeAt(i);
  return out;
}

function toBase64Url(bytes) {
  return bytesToB64(bytes).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/g, "");
}

function fromBase64Url(text) {
  const padded = text.replace(/-/g, "+").replace(/_/g, "/") + "===".slice((text.length + 3) % 4);
  return b64ToBytes(padded);
}

async function gzipBytes(bytes) {
  if (typeof CompressionStream !== "function") return null;
  const stream = new Blob([bytes]).stream().pipeThrough(new CompressionStream("gzip"));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}

async function gunzipBytes(bytes) {
  const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream("gzip"));
  return new Uint8Array(await new Response(stream).arrayBuffer());
}

async function buildShareHash() {
  applyLabels(readLabelForm());
  if (!loadedBytes) throw new Error("Load firmware before sharing");
  const meta = {
    v: 1,
    labels,
    kind: loadedKind,
    name: loadedName,
  };
  const json = new TextEncoder().encode(JSON.stringify(meta));
  const packedMeta = await gzipBytes(json);
  const metaBytes = packedMeta || json;
  const metaTag = packedMeta ? "z" : "j";
  if (loadedKind === "stock") {
    return "kfl1." + metaTag + "." + toBase64Url(metaBytes);
  }
  const packedFw = await gzipBytes(loadedBytes);
  const fwBytes = packedFw || loadedBytes;
  const fwTag = packedFw ? "z" : "r";
  return "kfl1." + metaTag + "." + toBase64Url(metaBytes) + "." + fwTag + "." + toBase64Url(fwBytes);
}

async function readShareHash() {
  const hash = location.hash.replace(/^#/, "");
  if (!hash.startsWith("kfl1.")) return null;
  const parts = hash.split(".");
  if (parts.length < 3) return null;
  let metaBytes = fromBase64Url(parts[2]);
  if (parts[1] === "z") metaBytes = await gunzipBytes(metaBytes);
  const meta = JSON.parse(new TextDecoder().decode(metaBytes));
  let bytes = null;
  if (parts.length >= 5) {
    bytes = fromBase64Url(parts[4]);
    if (parts[3] === "z") bytes = await gunzipBytes(bytes);
  }
  return { meta, bytes };
}

async function openShareOrStock() {
  try {
    const share = await readShareHash();
    if (!share) {
      await loadStock(true);
      return;
    }
    applyLabels(share.meta.labels || defaultLabels);
    if (share.bytes) {
      await loadBytes(share.bytes, share.meta.name || "shared firmware", "drop", share.meta.name || "shared.bin");
      setStatus("Opened shared firmware");
      return;
    }
    await loadStock(false);
    setStatus("Opened shared stock firmware");
  } catch (err) {
    setStatus("Could not open share link: " + err);
    await loadStock(true);
  }
}

document.getElementById("load-stock").addEventListener("click", () => {
  history.replaceState(null, "", location.pathname + location.search);
  loadStock(true).catch((err) => setStatus(String(err)));
});

function report(promise) {
  return promise.catch((err) => setStatus(String(err && err.message ? err.message : err)));
}

el("audio").addEventListener("click", () => report((async () => {
  if (!audioOn) worker.postMessage({ type: "rewind" });
  await setAudio(!audioOn);
  setStatus(audioOn ? "Audio started" : "Audio stopped");
})()));

el("audio-in3").addEventListener("click", () => report((async () => {
  if (!in3On && el("input-mode-in3").value === "live") await ensureAudio();
  setIn3(!in3On);
  setStatus(in3On ? "IN 3 started" : "IN 3 stopped");
})()));

el("start-all").addEventListener("click", () => report((async () => {
  await setAudio(true);
  setIn3(true);
  worker.postMessage({ type: "rewind" });
  setStatus("All inputs started together");
})()));

async function changeSource(which) {
  const main = which === "main";
  const select = el(main ? "input-mode" : "input-mode-in3");
  if (select.value === "live") {
    try {
      await connectCapture(which);
    } catch (err) {
      select.value = "silence";
      setStatus("Could not open the audio interface: " + err.message);
    }
  }
  if (select.value !== "live") releaseCapture(which);
  configureSoundCard();
  if (select.value === "wav") {
    el(main ? "wav-file" : "wav-file-in3").click();
    return;
  }
  const mode = select.value;
  if (main) worker.postMessage({ type: "input", mode, toneHz: 220 });
  else if (in3On) worker.postMessage({ type: "in3", on: true, mode, toneHz: 110 });
  const text = main
    ? { tone: "220 Hz test tone", silence: "Silent input" }[mode]
    : { tone: "IN 3 110 Hz tone", kick: "IN 3 kick drum", silence: "IN 3 silent" }[mode];
  if (text && !statusEl.textContent.startsWith("Could not")) setStatus(text);
}

el("input-mode").addEventListener("change", () => {
  setStatus("");
  report(changeSource("main"));
});
el("input-mode-in3").addEventListener("change", () => {
  setStatus("");
  report(changeSource("side"));
});
for (const which of ["main", "side"]) {
  el(which + "-device").addEventListener("change", () => report(
    connectCapture(which).catch((err) => {
      if (captures[which]) el(which + "-device").value = captures[which].id;
      throw err;
    })));
}
for (const id of ["main-channels", "side-channel", "reserve"]) {
  el(id).addEventListener("change", configureSoundCard);
}
el("output-device").addEventListener("change", () => report(chooseOutput()));
el("list-devices").addEventListener("click", () => report((async () => {
  // Browsers only name the devices once audio input is allowed.
  const stream = await openInterface("");
  await listDevices();
  stream.getTracks().forEach((track) => track.stop());
  setStatus("Devices listed");
})()));
el("measure").addEventListener("click", () => report((async () => {
  if (!captures.main) throw new Error("Set the IN 1 / IN 2 source to Audio interface first.");
  await setAudio(true);
  el("measure").disabled = true;
  setStatus("Measuring");
  audioNode.port.postMessage({ type: "measure" });
})()));
if (navigator.mediaDevices) {
  navigator.mediaDevices.addEventListener("devicechange", () => report(listDevices()));
}

document.getElementById("wav-file").addEventListener("change", async (event) => {
  const file = event.target.files[0];
  if (!file) return;
  const resampled = await decodeWav(file, true);
  worker.postMessage({ type: "wav", samples: resampled }, [resampled.buffer]);
  setStatus("WAV input: " + file.name);
});

document.getElementById("wav-file-in3").addEventListener("change", async (event) => {
  const file = event.target.files[0];
  if (!file) return;
  const resampled = await decodeWav(file, false);
  worker.postMessage({ type: "in3-wav", samples: resampled }, [resampled.buffer]);
  if (in3On) worker.postMessage({ type: "in3", on: true, mode: "wav" });
  setStatus("IN 3 WAV: " + file.name);
});

async function handleDrop(file) {
  const bytes = new Uint8Array(await file.arrayBuffer());
  const stem = file.name.replace(/\.(bin|elf)$/i, "");
  applyLabels({
    firmware: stem || defaultLabels.firmware,
    knobs: defaultLabels.knobs,
    buttons: defaultLabels.buttons,
    feet: defaultLabels.feet,
  });
  await loadBytes(bytes, file.name, "drop", file.name);
  document.getElementById("label-fw").focus();
  setStatus("Dropped " + file.name + ". Set labels, then copy a share link.");
}

const drop = document.getElementById("drop");
drop.addEventListener("dragover", (event) => event.preventDefault());
drop.addEventListener("drop", async (event) => {
  event.preventDefault();
  const file = event.dataTransfer.files[0];
  if (!file) return;
  await handleDrop(file);
});
document.getElementById("pedal").addEventListener("dragover", (event) => event.preventDefault());
document.getElementById("pedal").addEventListener("drop", async (event) => {
  event.preventDefault();
  const file = event.dataTransfer.files[0];
  if (!file) return;
  await handleDrop(file);
});

document.getElementById("apply-labels").addEventListener("click", () => {
  applyLabels(readLabelForm());
  setStatus("Labels applied");
});

document.getElementById("share-link").addEventListener("click", async () => {
  try {
    const hash = await buildShareHash();
    const url = location.origin + location.pathname + "#" + hash;
    const field = document.getElementById("share-url");
    field.hidden = false;
    field.value = url;
    history.replaceState(null, "", "#" + hash);
    try {
      await navigator.clipboard.writeText(url);
      setStatus("Share link copied");
    } catch (_err) {
      field.select();
      setStatus("Share link ready");
    }
  } catch (err) {
    setStatus(String(err));
  }
});

worker.onmessage = (event) => {
  const msg = event.data;
  if (msg.type === "status") setStatus(msg.text);
  else if (msg.type === "booted") setStatus("Booted in " + (msg.bootMs / 1000).toFixed(1) + " s");
  else if (msg.type === "frame") {
    audioCallbacks = msg.audio;
    drawFrame(msg.framebuffer, msg.leds);
  } else if (msg.type === "levels") {
    paintInputs(msg);
  } else if (msg.type === "speed") {
    if (msg.audio != null) audioCallbacks = msg.audio;
    if (msg.realtime != null) statusEl.dataset.speed = msg.realtime.toFixed(2);
  } else if (msg.type === "error") setStatus(msg.text);
};

worker.postMessage({ type: "input", mode: "tone", toneHz: 220 });
worker.postMessage({ type: "in3", on: false, mode: "tone", toneHz: 110 });
applyLabels(defaultLabels);
openShareOrStock().catch((err) => setStatus(String(err)));
