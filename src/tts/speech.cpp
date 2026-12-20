#include "tts/speech.h"
#include "tts/onnx.h"
#include "tts/text.h"
#include "util/json.h"
#include "util/sys.h"
#include <algorithm>
#include <cmath>
#include <mutex>

namespace tts {
namespace {

using nn::Tensor;

std::string file(const char* folder, const char* name) { return sys::join(sys::join(sys::modelDir(), folder), name); }
std::string ukFile(const char* name) { return file("liltts", name); }
std::string enFile(const char* name) { return file("liltts-en", name); }
std::string vadFile() { return file("vad", "silero_vad.onnx"); }
// the list of English voices: the voice.json the trainer writes (and earlier installs have), else voices.json of Hugging Face
std::string listFile() { return sys::exists(enFile("voice.json")) ? enFile("voice.json") : enFile("voices.json"); }

// the voices of the Ukrainian model and its moods, in the model's order
const char* const kVoices[] = {"Siren", "Boyd"};
const char* const kStyles[] = {"neutral", "excited", "angry", "happy", "annoyed", "sad", "surprised", "thoughtful", "curious",
                               "whispers", "shouting", "sarcastic", "laughing"};

// each is read once, when first needed; a failure is tried again the next time
struct Uk {
    std::mutex m;
    bool loaded = false;
    nn::Model model;
    Ukrainian text;
} uk;
struct En {
    std::mutex m;
    bool loaded = false;
    nn::Model model;
    English text;
    std::vector<std::string> symbols;
} en;
struct Vad {
    std::mutex m;
    bool loaded = false;
    nn::Model model;
    Tensor state;
    std::vector<float> held, tail;
} vad;

bool unpacked(const std::string& path, std::string& out, std::string& err) {
    std::string packed;
    if (sys::readFile(path, packed)) out = gunzip(packed);
    if (out.empty()) { err = "cannot read " + path; return false; }
    return true;
}
bool loadUk(std::string& err) {
    if (uk.loaded) return true;
    std::string words;
    if (!uk.model.load(ukFile("model.onnx"), err) || !unpacked(ukFile("stress.bin.gz"), words, err)) return false;
    if (!uk.text.dictionary(std::move(words), err)) return false;
    return uk.loaded = true;
}
bool loadEn(std::string& err) {
    if (en.loaded) return true;
    std::string list, words;
    if (!en.model.load(enFile("model.onnx"), err) || !unpacked(enFile("cmudict.dict.gz"), words, err)) return false;
    bool ok = false;
    if (sys::readFile(listFile(), list)) {
        const Json j = Json::parse(list, &ok);
        en.symbols.clear();
        for (const Json& s : j.get("symbols").a) en.symbols.push_back(s.s);
    }
    if (!ok || en.symbols.empty()) { err = "the list of English voices cannot be read"; return false; }
    en.text.dictionary(words);
    return en.loaded = true;
}

// resampling with a short windowed sinc; going up, what would fold back is cut first
std::vector<float> shift(const float* audio, size_t n, double r) {
    if (r == 1) return std::vector<float>(audio, audio + n);
    std::vector<float> out((size_t)std::floor((double)n / r));
    const double cut = std::min(1.0, 1 / r) * 0.97, pi = 3.14159265358979323846;
    const int reach = 12;
    for (size_t i = 0; i < out.size(); i++) {
        const double at = (double)i * r;
        const long long first = std::max<long long>(0, (long long)std::ceil(at - reach));
        const long long last = std::min<long long>((long long)n - 1, (long long)std::floor(at + reach));
        double sum = 0, weight = 0;
        for (long long k = first; k <= last; k++) {
            const double d = at - (double)k, x = pi * cut * d;
            const double w = (d ? std::sin(x) / x : 1) * (0.5 + 0.5 * std::cos(pi * d / reach));
            sum += audio[k] * w;
            weight += w;
        }
        out[i] = weight ? (float)(sum / weight) : 0.f;
    }
    return out;
}

// ---------- the speech detector ----------
const size_t kStep = 512, kBefore = 64;         // the model hears 512 samples at 16 kHz, with the 64 before them

std::vector<float> to16k(const float* data, size_t n, int rate) {
    const double step = rate / 16000.0;
    std::vector<float> out((size_t)std::floor((double)n / step));
    for (size_t i = 0; i < out.size(); i++) {
        const size_t a = (size_t)std::floor((double)i * step);
        const size_t b = std::max(a + 1, (size_t)std::floor((double)(i + 1) * step));
        double s = 0;
        for (size_t k = a; k < b && k < n; k++) s += data[k];
        out[i] = (float)(s / (double)(b - a));
    }
    return out;
}
bool listen(const float* step, std::vector<float>& tail, Tensor& state, float& sure, std::string& err) {
    Tensor input = Tensor::floats({1, (int64_t)(kBefore + kStep)});
    std::copy(tail.begin(), tail.end(), input.fp());
    std::copy(step, step + kStep, input.fp() + kBefore);
    tail.assign(input.fp() + kStep, input.fp() + kStep + kBefore);
    std::map<std::string, Tensor> in{{"input", input}, {"state", state}, {"sr", Tensor::scalar(16000)}}, out;
    if (!vad.model.run(in, out, err)) return false;
    if (!out["output"].size() || !out["stateN"].size()) { err = "this is not the speech detector the app knows"; return false; }
    state = out["stateN"];
    sure = out["output"].fp()[0];
    return true;
}
bool loadVad(std::string& err) {
    if (vad.loaded) return true;
    if (!vad.model.load(vadFile(), err)) return false;
    vad.state = Tensor::floats({2, 1, 128});
    vad.tail.assign(kBefore, 0.f);
    return vad.loaded = true;
}

}  // namespace

bool ukReady() {
    return sys::exists(ukFile("model.onnx")) && sys::exists(ukFile("stress.bin.gz"));
}
bool enReady() {
    return sys::exists(enFile("model.onnx")) && sys::exists(enFile("cmudict.dict.gz")) && sys::exists(listFile());
}
bool vadReady() { return sys::exists(vadFile()); }

std::string englishVoices() {
    std::string list;
    if (!sys::readFile(listFile(), list)) return std::string();
    bool ok = false;
    const Json j = Json::parse(list, &ok);
    if (!ok) return std::string();
    Json voices = Json::array();
    for (const Json& v : j.get("voices").a) {
        Json o = Json::object();
        o["name"] = v.str("name");
        o["man"] = v.has("gender") ? v.str("gender").compare(0, 1, "m") == 0 : v.boolean("man", false);
        voices.push(o);
    }
    Json out = Json::object();
    out["voices"] = voices;
    return out.dump();
}

namespace {

// the most sounds the models take at once: the time and memory they need grow with the square of it
const size_t kMostSounds = 512;

bool speakPiece(const Request& r, const std::string& text, std::vector<float>& audio, std::string& err);

}  // namespace

bool speak(const Request& r, std::vector<float>& audio, std::string& err) {
    audio.clear();
    const bool english = r.lang == "en";
    std::lock_guard<std::mutex> lock(english ? en.m : uk.m);
    if (!(english ? loadEn(err) : loadUk(err))) return false;
    if (r.text.empty()) return true;
    if (r.text.size() > 4000) { err = "the sentence is too long"; return false; }
    return speakPiece(r, r.text, audio, err);
}

namespace {

// adds the speech of one stretch of text; a stretch with too many sounds is halved at a space
bool speakPiece(const Request& r, const std::string& text, std::vector<float>& audio, std::string& err) {
    const bool english = r.lang == "en";
    Said said = english ? en.text.phonemize(text, en.symbols, r.sounds) : uk.text.phonemize(text);
    if (said.ids.empty()) return true;
    if (said.ids.size() > kMostSounds) {
        size_t cut = text.rfind(' ', text.size() / 2);
        if (cut == std::string::npos || cut == 0) cut = text.find(' ', text.size() / 2);
        if (cut == std::string::npos || cut == 0 || cut + 1 >= text.size()) { err = "a word is too long to be said"; return false; }
        return speakPiece(r, text.substr(0, cut), audio, err) && speakPiece(r, text.substr(cut + 1), audio, err);
    }

    // The character's speed and pitch. These voices take no notice of the models' own pitch input, so the speech is made
    // slower or faster by the pitch ratio and then played that much faster or slower: the length stays the speed asked for.
    const double ratio = std::pow(2.0, std::min(4.0, std::max(-4.0, r.pitch)) / 12);
    const double speed = std::min(1.6, std::max(0.6, r.speed > 0 ? r.speed : 1.0)) / ratio;

    std::map<std::string, Tensor> in, out;
    in["tokens"] = Tensor::row(said.ids);
    in["stress"] = Tensor::row(said.stress);
    in["speed"] = Tensor::oneFloat((float)speed);
    in["pitch_shift"] = Tensor::oneFloat(0);
    in["pitch_range"] = Tensor::oneFloat(1);
    if (english) {
        std::string list;
        sys::readFile(listFile(), list);
        const Json j = Json::parse(list);
        const Json& voices = j.get("voices");
        int index = voices.a.empty() ? 0 : voices.a[0].integer("index", 0);
        for (const Json& v : voices.a) if (v.str("name") == r.voice) index = v.integer("index", 0);
        in["voice"] = Tensor::one(index);
    } else {
        int voice = 0, style = 0;
        for (int i = 0; i < 2; i++) if (r.voice == kVoices[i]) voice = i;
        for (int i = 0; i < 13; i++) if (r.style == kStyles[i]) style = i;
        in["voice"] = Tensor::one(voice);
        in["style"] = Tensor::one(style);
        in["style_strength"] = Tensor::oneFloat(1);
    }
    if (!(english ? en.model : uk.model).run(in, out, err)) return false;
    const Tensor& a = out["audio"];
    if (a.type != nn::kFloat) { err = "the voice model gave no sound"; return false; }
    const std::vector<float> part = shift(a.fp(), a.size(), ratio);
    audio.insert(audio.end(), part.begin(), part.end());
    return true;
}

}  // namespace

bool hear(const float* samples, size_t n, int rate, float& speech, std::string& err) {
    speech = -1;
    if (rate < 8000 || rate > 384000) { err = "an impossible sample rate"; return false; }
    std::lock_guard<std::mutex> lock(vad.m);
    if (!loadVad(err)) return false;
    const std::vector<float> added = to16k(samples, n, rate);
    vad.held.insert(vad.held.end(), added.begin(), added.end());
    size_t at = 0;
    for (; at + kStep <= vad.held.size(); at += kStep) {
        float sure = 0;
        if (!listen(vad.held.data() + at, vad.tail, vad.state, sure, err)) { vad.held.clear(); return false; }
        speech = std::max(speech, sure);
    }
    vad.held.erase(vad.held.begin(), vad.held.begin() + at);
    return true;
}

bool judge(const float* samples, size_t n, int rate, float& seconds, std::string& err) {
    seconds = 0;
    if (rate < 8000 || rate > 384000) { err = "an impossible sample rate"; return false; }
    std::lock_guard<std::mutex> lock(vad.m);
    if (!loadVad(err)) return false;
    const std::vector<float> all = to16k(samples, n, rate);
    Tensor state = Tensor::floats({2, 1, 128});
    std::vector<float> before(kBefore, 0.f);
    int count = 0;
    for (size_t at = 0; at + kStep <= all.size(); at += kStep) {
        float sure = 0;
        if (!listen(all.data() + at, before, state, sure, err)) return false;
        if (sure > 0.5f) count++;
    }
    seconds = (float)(count * kStep) / 16000.f;
    return true;
}

}  // namespace tts
