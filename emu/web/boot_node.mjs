import { readFileSync } from "node:fs";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { KfMachine } from "./kf_machine.js";

const require = createRequire(import.meta.url);
const unicornPath = process.env.KF_UNICORN_JS || require.resolve("@alexaltea/unicorn-js/arm");
const MUnicorn = require(unicornPath);

const image = process.argv[2] || fileURLToPath(new URL("../../firmware/build/Kickflasher.elf", import.meta.url));
const uc = await MUnicorn();
const machine = new KfMachine(uc);
machine.load(readFileSync(image));
const t0 = Date.now();
machine.boot();
const t1 = Date.now();
console.log(`boot_ms=${t1 - t0}`);
console.log(`audio=${machine.audioCallbacks} spi1=${machine.spi1Bytes} fb=${machine.fbNonzero()} effect=${machine.effectIndex()} pc=0x${machine.pc().toString(16)}`);

const start = machine.audioCallbacks;
const b0 = Date.now();
while (machine.audioCallbacks < start + 200) machine.runSlice(12000);
const wall = (Date.now() - b0) / 1000;
const got = machine.audioCallbacks - start;
console.log(`bench_callbacks=${got} wall=${wall.toFixed(3)} factor=${(got * 0.001 / wall).toFixed(3)}`);
