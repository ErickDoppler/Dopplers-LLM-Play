"use strict";
// The liltts voices (https://github.com/skypro1111/liltts) off the page's own thread: Ukrainian from MODEL\liltts, English
// from MODEL\liltts-en, both served by the app. For Ukrainian the order of voices and styles is the model's.
importScripts("/tts/ort.wasm.min.js");

const VOICES = ["Siren", "Boyd"];
const STYLES = ["neutral", "excited", "angry", "happy", "annoyed", "sad", "surprised", "thoughtful", "curious",
  "whispers", "shouting", "sarcastic", "laughing"];
let ready = null, readyEn = null;

async function file(name) {
  const r = await fetch("/tts/" + name);
  if (!r.ok) throw new Error("the voice file " + name + " is missing");
  return r;
}
async function open(name) {
  ort.env.wasm.wasmPaths = "/tts/";
  ort.env.wasm.numThreads = 1;
  return ort.InferenceSession.create(await (await file(name)).arrayBuffer(), { executionProviders: ["wasm"] });
}
async function unpack(name) {
  return new Response((await file(name)).body.pipeThrough(new DecompressionStream("gzip"))).arrayBuffer();
}
async function load() {
  importScripts("/tts/uk-frontend.js");
  const session = await open("model.onnx");
  UkFrontend.install(new Uint8Array(await unpack("stress.bin.gz")));
  return session;
}
async function loadEn() {
  importScripts("/tts/en-frontend.js");
  const session = await open("en/model.onnx"), voice = await (await file("en/voice.json")).json();
  EnFrontend.install(new TextDecoder().decode(await unpack("en/cmudict.dict.gz")));
  return { session, voice };
}

const row = a => new ort.Tensor("int64", BigInt64Array.from(a, v => BigInt(v)), [1, a.length]);
const whole = v => new ort.Tensor("int64", BigInt64Array.of(BigInt(v)), [1]);
const real = v => new ort.Tensor("float32", Float32Array.of(v), [1]);

// The character's speed and pitch. These voices take no notice of the models' own pitch input, so the speech is made
// slower or faster by the pitch ratio and then played that much faster or slower: the length stays the speed asked for.
const ratio = m => Math.pow(2, Math.min(4, Math.max(-4, +m.pitch || 0)) / 12);
const howSpeed = m => real(Math.min(1.6, Math.max(0.6, +m.speed || 1)) / ratio(m));
// resampling with a short windowed sinc; going up, what would fold back is cut first
function shift(audio, r) {
  if (r === 1) return audio;
  const out = new Float32Array(Math.floor(audio.length / r)), cut = Math.min(1, 1 / r) * 0.97, reach = 12;
  for (let i = 0; i < out.length; i++) {
    const at = i * r, first = Math.max(0, Math.ceil(at - reach)), last = Math.min(audio.length - 1, Math.floor(at + reach));
    let sum = 0, weight = 0;
    for (let k = first; k <= last; k++) {
      const d = at - k, x = Math.PI * cut * d, w = (d ? Math.sin(x) / x : 1) * (0.5 + 0.5 * Math.cos(Math.PI * d / reach));
      sum += audio[k] * w; weight += w;
    }
    out[i] = weight ? sum / weight : 0;
  }
  return out;
}

async function speakEn(en, m) {
  EnFrontend.own(m.sounds);
  const said = EnFrontend.phonemize(m.text, en.voice.symbols);
  if (!said) return new Float32Array(0);
  const voice = en.voice.voices.find(v => v.name === m.voice) || en.voice.voices[0];
  const out = await en.session.run({ tokens: row(said.ids), stress: row(said.stress), voice: whole(voice.index),
    speed: howSpeed(m), pitch_shift: real(0), pitch_range: real(1) }, ["audio"]);
  return shift(new Float32Array(out.audio.data), ratio(m));
}

async function speak(session, m) {
  let said;
  try { said = UkFrontend.phonemize(m.text); }
  catch (e) { if (e instanceof UkFrontend.NothingToPronounce) return new Float32Array(0); throw e; }
  const out = await session.run({
    tokens: row(said.ids), stress: row(said.stress), voice: whole(Math.max(0, VOICES.indexOf(m.voice))),
    speed: howSpeed(m), pitch_shift: real(0), pitch_range: real(1),
    style: whole(Math.max(0, STYLES.indexOf(m.style))), style_strength: real(1),
  }, ["audio"]);
  return shift(new Float32Array(out.audio.data), ratio(m));
}

// one request at a time, in the order they came
let line = Promise.resolve();
onmessage = e => {
  const m = e.data;
  line = line.then(async () => {
    try {
      let audio = new Float32Array(0);
      if (m.lang === "en") {
        const en = await (readyEn = readyEn || loadEn());
        if (m.text) audio = await speakEn(en, m);
      } else {
        const session = await (ready = ready || load());
        if (m.text) audio = await speak(session, m);
      }
      postMessage({ id: m.id, audio }, [audio.buffer]);
    } catch (x) {
      if (m.lang === "en") readyEn = null; else ready = null;
      postMessage({ id: m.id, error: String(x && x.message || x) });
    }
  });
};
