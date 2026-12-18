"use strict";
// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Erick Doppler
// Loads the English model and speaks, off the page's own thread.
const RUNTIME = "vendor/ort-1.20.1/";           // ONNX Runtime Web, see README
importScripts(RUNTIME + "ort.wasm.min.js", "en-frontend.js");

async function file(name) {
  const r = await fetch(name);
  if (!r.ok) throw new Error(name + " is missing");
  return r;
}
async function load() {
  ort.env.wasm.wasmPaths = new URL(RUNTIME, self.location.href).href;    // must be a full address
  ort.env.wasm.numThreads = 1;
  const info = await (await file("model/voices.json")).json();
  const session = await ort.InferenceSession.create(await (await file("model/model.onnx")).arrayBuffer(), { executionProviders: ["wasm"] });
  const packed = (await file("model/cmudict.dict.gz")).body.pipeThrough(new DecompressionStream("gzip"));
  EnFrontend.install(await new Response(packed).text());
  return { info, session };
}

const row = a => new ort.Tensor("int64", BigInt64Array.from(a, v => BigInt(v)), [1, a.length]);
const whole = v => new ort.Tensor("int64", BigInt64Array.of(BigInt(v)), [1]);
const real = v => new ort.Tensor("float32", Float32Array.of(v), [1]);

const ready = load();
ready.then(m => postMessage({ voices: m.info.voices }), e => postMessage({ error: e.message }));
onmessage = async e => {
  try {
    const { info, session } = await ready;
    const said = EnFrontend.phonemize(e.data.text, info.symbols);
    if (!said) throw new Error("there is nothing to pronounce in this text");
    if (said.ids.length > info.max_tokens) throw new Error("the text is too long: speak it a sentence at a time");
    const out = await session.run({ tokens: row(said.ids), stress: row(said.stress), voice: whole(e.data.voice),
      speed: real(1), pitch_shift: real(0), pitch_range: real(1) }, ["audio"]);
    const audio = new Float32Array(out.audio.data);
    postMessage({ audio, rate: info.sample_rate }, [audio.buffer]);
  } catch (x) { postMessage({ error: String(x && x.message || x) }); }
};
