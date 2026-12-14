"use strict";
// Tells a human voice from other sounds (Silero VAD, https://github.com/snakers4/silero-vad), off the page's thread.
// Takes the microphone's sound as it comes and answers each piece with how likely it holds speech (0 to 1).
importScripts("/tts/ort.wasm.min.js");

const STEP = 512, BEFORE = 64;                  // the model hears 512 samples at 16 kHz, with the 64 before them
let session = null, state = null, held = new Float32Array(0), tail = new Float32Array(BEFORE);

const loading = (async () => {
  ort.env.wasm.wasmPaths = "/tts/";
  ort.env.wasm.numThreads = 1;
  const r = await fetch("/tts/silero_vad.onnx");
  if (!r.ok) throw new Error("the speech detector is missing");
  session = await ort.InferenceSession.create(await r.arrayBuffer(), { executionProviders: ["wasm"] });
  state = new ort.Tensor("float32", new Float32Array(2 * 128), [2, 1, 128]);
})();

function to16k(data, rate) {
  const step = rate / 16000, out = new Float32Array(Math.floor(data.length / step));
  for (let i = 0; i < out.length; i++) {
    const a = Math.floor(i * step), b = Math.max(a + 1, Math.floor((i + 1) * step));
    let s = 0; for (let k = a; k < b; k++) s += data[k] || 0;
    out[i] = s / (b - a);
  }
  return out;
}

async function hear(data, rate) {
  await loading;
  const added = to16k(data, rate), all = new Float32Array(held.length + added.length);
  all.set(held); all.set(added, held.length);
  let at = 0, most = -1;
  for (; at + STEP <= all.length; at += STEP) {
    const input = new Float32Array(BEFORE + STEP);
    input.set(tail); input.set(all.subarray(at, at + STEP), BEFORE);
    tail = input.slice(STEP);
    const out = await session.run({ input: new ort.Tensor("float32", input, [1, input.length]), state,
      sr: new ort.Tensor("int64", BigInt64Array.of(16000n), []) });
    state = out.stateN;
    most = Math.max(most, out.output.data[0]);
  }
  held = all.slice(at);
  return most;
}

// a finished stretch, listened to again from a clean start: for how many seconds it holds a voice
async function voiced(data, rate) {
  await loading;
  const all = to16k(data, rate);
  let own = new ort.Tensor("float32", new Float32Array(2 * 128), [2, 1, 128]), before = new Float32Array(BEFORE), sure = 0;
  for (let at = 0; at + STEP <= all.length; at += STEP) {
    const input = new Float32Array(BEFORE + STEP);
    input.set(before); input.set(all.subarray(at, at + STEP), BEFORE);
    before = input.slice(STEP);
    const out = await session.run({ input: new ort.Tensor("float32", input, [1, input.length]), state: own,
      sr: new ort.Tensor("int64", BigInt64Array.of(16000n), []) });
    own = out.stateN;
    if (out.output.data[0] > 0.5) sure++;
  }
  return sure * STEP / 16000;
}

let line = Promise.resolve();
onmessage = e => {
  const m = e.data;
  line = line.then(async () => {
    try {
      if (m.judge) postMessage({ judged: m.judge, seconds: await voiced(m.data, m.rate) });
      else postMessage({ id: m.id, speech: await hear(m.data, m.rate) });
    }
    catch (x) { postMessage({ id: m.id, error: String(x && x.message || x) }); }
  });
};
