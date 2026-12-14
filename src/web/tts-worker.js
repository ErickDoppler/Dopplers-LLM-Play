"use strict";
// The Ukrainian voice (liltts, https://github.com/skypro1111/liltts) off the page's own thread.
// Its files are the ones in MODEL\liltts, served by the app; the order of voices and styles is the model's.
importScripts("/tts/ort.wasm.min.js", "/tts/uk-frontend.js");

const VOICES = ["Siren", "Boyd"];
const STYLES = ["neutral", "excited", "angry", "happy", "annoyed", "sad", "surprised", "thoughtful", "curious",
  "whispers", "shouting", "sarcastic", "laughing"];
let ready = null;

async function file(name) {
  const r = await fetch("/tts/" + name);
  if (!r.ok) throw new Error("the voice file " + name + " is missing");
  return r;
}
async function load() {
  ort.env.wasm.wasmPaths = "/tts/";
  ort.env.wasm.numThreads = 1;
  const session = await ort.InferenceSession.create(await (await file("model.onnx")).arrayBuffer(), { executionProviders: ["wasm"] });
  const unpacked = (await file("stress.bin.gz")).body.pipeThrough(new DecompressionStream("gzip"));
  UkFrontend.install(new Uint8Array(await new Response(unpacked).arrayBuffer()));
  return session;
}

async function speak(session, m) {
  let said;
  try { said = UkFrontend.phonemize(m.text); }
  catch (e) { if (e instanceof UkFrontend.NothingToPronounce) return new Float32Array(0); throw e; }
  const row = a => new ort.Tensor("int64", BigInt64Array.from(a, v => BigInt(v)), [1, a.length]);
  const whole = v => new ort.Tensor("int64", BigInt64Array.of(BigInt(v)), [1]);
  const real = v => new ort.Tensor("float32", Float32Array.of(v), [1]);
  const out = await session.run({
    tokens: row(said.ids), stress: row(said.stress), voice: whole(Math.max(0, VOICES.indexOf(m.voice))),
    speed: real(1), pitch_shift: real(0), pitch_range: real(1),
    style: whole(Math.max(0, STYLES.indexOf(m.style))), style_strength: real(1),
  }, ["audio"]);
  return new Float32Array(out.audio.data);
}

// one request at a time, in the order they came
let line = Promise.resolve();
onmessage = e => {
  const m = e.data;
  line = line.then(async () => {
    try {
      ready = ready || load();
      const session = await ready;
      const audio = m.text ? await speak(session, m) : new Float32Array(0);
      postMessage({ id: m.id, audio }, [audio.buffer]);
    } catch (x) {
      ready = null;
      postMessage({ id: m.id, error: String(x && x.message || x) });
    }
  });
};
