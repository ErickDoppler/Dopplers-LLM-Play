#include "core/voice.h"
#include "core/settings.h"
#include "util/sys.h"
#include "whisper.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace voice {
namespace {
std::mutex g_one;                                  // one recording at a time: it takes all the threads it gets
std::string model() { return sys::join(sys::modelDir(), "whisper\\ggml-large-v3-turbo-q5_0.bin"); }
// whisper.cpp is built into the app for processors with AVX2
bool processorFits() { return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma"); }

int threads() {
    SYSTEM_INFO si; GetSystemInfo(&si);
    return std::max(2, std::min(16, (int)si.dwNumberOfProcessors / 2));
}
// the model for hands-free listening: a small one when there is one, it is several times quicker
std::string listeningModel() {
    for (const char* small : {"ggml-small-q5_1.bin", "ggml-base-q5_1.bin"})
        if (sys::exists(sys::join(sys::modelDir(), std::string("whisper\\") + small))) return small;
    return "ggml-large-v3-turbo-q5_0.bin";
}

void quiet(ggml_log_level level, const char* text, void*) {
    if (level == GGML_LOG_LEVEL_ERROR) sys::log("voice: " + sys::trim(text));
}
// the file is opened here: whisper's own way of opening it does not take every letter a folder name may have
whisper_context* load(const std::string& name) {
    static const bool once = [] { whisper_log_set(quiet, nullptr); ggml_log_set(quiet, nullptr); return true; }();
    (void)once;
    FILE* f = _wfopen(sys::widen(sys::join(sys::modelDir(), "whisper\\" + name)).c_str(), L"rb");
    if (!f) return nullptr;
    whisper_model_loader from{};
    from.context = f;
    from.read = [](void* c, void* out, size_t n) { return fread(out, 1, n, (FILE*)c); };
    from.eof = [](void* c) { return feof((FILE*)c) != 0; };
    from.close = [](void* c) { fclose((FILE*)c); };
    whisper_context_params p = whisper_context_default_params();
    p.use_gpu = false;                              // the graphics card stays with the language model
    whisper_context* ctx = whisper_init_with_params(&from, p);
    if (!ctx) sys::log("voice: the speech model could not be loaded: " + name);
    return ctx;
}

// the model kept loaded while hands-free talk is on
struct Resident { whisper_context* ctx = nullptr; std::string model; } g_res;

void residentStop() {
    if (g_res.ctx) whisper_free(g_res.ctx);
    g_res = Resident();
}
bool residentStart() {
    const std::string use = listeningModel();
    if (g_res.ctx && g_res.model == use) return true;
    residentStop();
    g_res.ctx = load(use);
    if (g_res.ctx) g_res.model = use;
    return g_res.ctx != nullptr;
}

// the samples of the page's recordings: 16 kHz, one channel, 16 bits
bool samplesOf(const std::string& wav, std::vector<float>& out) {
    auto word = [&](size_t at, int bytes) { unsigned v = 0; for (int i = 0; i < bytes; i++) v |= (unsigned)(unsigned char)wav[at + i] << (8 * i); return v; };
    if (wav.size() < 44 || wav.compare(0, 4, "RIFF") != 0 || wav.compare(8, 4, "WAVE") != 0) return false;
    bool right = false;
    for (size_t at = 12; at + 8 <= wav.size();) {
        const size_t size = word(at + 4, 4), body = at + 8;
        if (wav.compare(at, 4, "fmt ") == 0 && size >= 16 && body + 16 <= wav.size())
            right = word(body, 2) == 1 && word(body + 2, 2) == 1 && word(body + 4, 4) == 16000 && word(body + 14, 2) == 16;
        else if (wav.compare(at, 4, "data") == 0) {
            const size_t n = std::min(size, wav.size() - body) / 2;
            out.resize(n);
            for (size_t i = 0; i < n; i++) out[i] = (float)(short)word(body + 2 * i, 2) / 32768.f;
            return right;
        }
        at = body + size + (size & 1);
    }
    return false;
}

std::string joined(const std::string& heard);

// quick: hands-free talk, one try and only as much of the model's half minute as the clip needs
bool read(whisper_context* ctx, const std::vector<float>& samples, const std::string& language, const std::string& prompt, bool quick,
          std::string& text) {
    whisper_full_params p = whisper_full_default_params(quick ? WHISPER_SAMPLING_GREEDY : WHISPER_SAMPLING_BEAM_SEARCH);
    p.n_threads = threads();
    p.language = language.c_str();
    p.initial_prompt = prompt.empty() ? nullptr : prompt.c_str();
    p.no_timestamps = true;
    p.print_progress = p.print_realtime = p.print_timestamps = p.print_special = false;
    if (quick) {
        p.greedy.best_of = 1;
        // 50 steps a second
        p.audio_ctx = std::max(512, std::min(1500, (int)(samples.size() / 16000.0 * 50) + 128));
    } else {
        p.beam_search.beam_size = 5;
    }
    double until = sys::now() + 300;
    p.abort_callback = [](void* at) { return sys::now() > *(double*)at; };
    p.abort_callback_user_data = &until;
    if (whisper_full(ctx, p, samples.data(), (int)samples.size()) != 0 || sys::now() > until) return false;
    std::string heard;
    for (int i = 0, n = whisper_full_n_segments(ctx); i < n; i++) heard += std::string(whisper_full_get_segment_text(ctx, i)) + "\n";
    text = joined(heard);
    return true;
}

// one line per stretch of speech
std::string joined(const std::string& heard) {
    std::string text;
    for (size_t p = 0; p < heard.size();) {
        size_t q = heard.find('\n', p);
        if (q == std::string::npos) q = heard.size();
        const std::string line = sys::trim(heard.substr(p, q - p));
        p = q + 1;
        if (line.empty() || line == "[BLANK_AUDIO]") continue;
        text += (text.empty() ? "" : " ") + line;
    }
    return text;
}
}

void keep(bool on) {
    std::lock_guard<std::mutex> g(g_one);
    if (on && ready()) residentStart();
    else residentStop();
}

bool ready() { return processorFits() && sys::exists(model()); }

bool transcribe(const std::string& wav, std::string& text, std::string& err, const std::string& hint, bool quick) {
    if (!processorFits()) { err = "voice input needs a processor with AVX2"; return false; }
    if (!ready()) { err = "voice input needs a download: Settings > Models > Downloads"; return false; }
    std::vector<float> samples;
    if (!samplesOf(wav, samples)) { err = "this is not a recording"; return false; }
    std::lock_guard<std::mutex> g(g_one);
    std::string word, prompt;
    for (char c : hint) if ((unsigned char)c >= 128 || isalnum((unsigned char)c) || c == ' ' || c == '-' || c == ',') word += c;
    // a whole sentence: a bare name as the hint is taken as said already and left out of the text
    if (!word.empty()) prompt = "A talk with an assistant called " + word.substr(0, 200) + ".";
    // told the language, it does not have to find it out first, which saves about a second
    std::string language = Settings::get().str("speech_lang");
    if (language.size() != 2) language = "auto";
    // finding the language out by itself, the reader now and then takes Ukrainian for Russian: what came out in Cyrillic
    // without a single letter that only Ukrainian has is read once more, told that it is Ukrainian
    const bool noRussian = Settings::get().str("no_russian") != "off";
    if (noRussian && language == "ru") language = "uk";
    auto soundsRussian = [&](const std::string& said) {
        if (!noRussian || language != "auto") return false;
        bool cyrillic = false;
        for (size_t i = 0; i + 1 < said.size(); i++) {
            const unsigned char a = said[i], b = said[i + 1];
            if (a != 0xD0 && a != 0xD1 && a != 0xD2) continue;
            cyrillic = true;                                  // і ї є ґ, small and capital
            if ((a == 0xD1 && (b == 0x96 || b == 0x97 || b == 0x94)) || (a == 0xD0 && (b == 0x86 || b == 0x87 || b == 0x84)) ||
                (a == 0xD2 && (b == 0x90 || b == 0x91))) return false;
        }
        return cyrillic;
    };
    // while hands-free talk is on the model stays loaded; otherwise it is loaded for this recording only
    const std::string use = quick ? listeningModel() : "ggml-large-v3-turbo-q5_0.bin";
    whisper_context* ctx = nullptr;
    bool own = false;
    if (quick && residentStart()) ctx = g_res.ctx;
    else if (g_res.ctx && g_res.model == use) ctx = g_res.ctx;
    else { ctx = load(use); own = ctx != nullptr; }
    if (!ctx) { err = "the speech model could not be loaded"; return false; }
    bool ok = read(ctx, samples, language, prompt, quick, text);
    if (ok && soundsRussian(text)) {                          // once more, as Ukrainian
        std::string again;
        if (read(ctx, samples, "uk", prompt, quick, again)) text = again;
    }
    if (own) whisper_free(ctx);
    if (!ok) { sys::log("voice: whisper failed"); err = "the speech could not be read"; return false; }
    return true;
}
}  // namespace voice
