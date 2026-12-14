// The part of Engine that talks to STRATA: starting the right engine for a model file, and answering.
#include "core/engine.h"
#include "core/gguf.h"
#include "core/inkling.h"
#include "core/settings.h"
#include "util/sys.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

namespace {
bool endsWith(const std::string& s, const char* e) {
    const size_t n = strlen(e);
    return s.size() >= n && s.compare(s.size() - n, n, e) == 0;
}
std::string folderOf(const std::string& path) { return path.substr(0, path.find_last_of("\\/")); }
// the first file next to the pack whose name has `part` and ends with `ext`
std::string beside(const std::string& pack, const char* part, const char* ext, const char* better = "") {
    const std::string dir = folderOf(pack);
    std::vector<std::string> files;
    sys::listFiles(dir, files, 0);
    std::sort(files.begin(), files.end());
    std::string found;
    for (auto& f : files) {
        const std::string l = sys::lower(f);
        if (l.find(part) == std::string::npos || !endsWith(l, ext)) continue;
        if (found.empty() || (*better && l.find(better) != std::string::npos)) found = sys::join(dir, f);
    }
    return found;
}
std::string unbase64(const std::string& s) {
    std::string out;
    int bits = 0, value = 0;
    for (char c : s) {
        int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (d < 0) continue;
        value = (value << 6) | d;
        bits += 6;
        if (bits >= 8) { bits -= 8; out += (char)((value >> bits) & 0xFF); }
    }
    return out;
}
}

// Each engine has its own folder under DATA\strata.
std::string Engine::engineExe(Family f) {
    const std::string dir = sys::join(sys::dataDir(), f == Family::Qwen4 ? "strata\\engine" : "strata\\inkling");
    const char* name = f == Family::Qwen4 ? "strata-q4-lite.exe" : "strata-inkling.exe";
    std::vector<std::string> files;
    sys::listFiles(dir, files, 3);
    for (auto& x : files) if (sys::lower(sys::fileName(x)) == name) return sys::join(dir, x);
    return "";
}

// Qwen4's packs come with a tokenizer folder. An Inkling .gguf carries its tokenizer inside, which the engine writes
// out once; an Inkling pack needs a tokenizer.json next to it.
bool Engine::loadTokenizer(const std::string& model, std::string& err) {
    const std::string path = modelPath(model), dir = folderOf(path);
    std::string file;
    if (family(model) == Family::Qwen4) file = sys::join(dir, "tokenizer\\tokenizer.json");
    else if (endsWith(sys::lower(path), ".strata")) {
        file = sys::join(dir, "tokenizer.json");
        if (!sys::exists(file)) file = sys::join(dir, "tokenizer\\tokenizer.json");
    } else {
        const std::string out = sys::join(sys::dataDir(), "strata\\tokenizers\\" + sys::fileName(path) + "-" + std::to_string(sys::fileSize(path)));
        file = sys::join(out, "tokenizer.hf.json");
        if (!sys::exists(file)) {
            sys::makeDirs(out);
            const std::string exe = engineExe(Family::Inkling);
            std::string text;
            unsigned long code = 1;
            if (!sys::runCapture(exe, "--export-tokenizer \"" + path + "\" \"" + out + "\"", folderOf(exe), text, code, 120000) || !sys::exists(file)) {
                err = "this file cannot run here: STRATA reads Inkling-2-Mini .gguf files and its own .strata packs";
                return false;
            }
        }
    }
    if (tokFor_ != file) {
        if (!tok_.load(file, err)) return false;
        tokFor_ = file;
    }
    return true;
}

// The lookup table of a Qwen4 model is read row by row: from memory when Windows has the file cached, else from the
// drive, which makes the first answers slow. So it is read through once, also before the model loads.
void Engine::warmCache(const std::string& model) {
    if (model.empty() || !plentyOfRam() || family(model) != Family::Qwen4) return;
    const std::string path = modelPath(model);
    if (sys::exists(path)) warm(beside(path, "-ple-", ".gguf", "q8"));
}

bool Engine::launch(const std::string& model, std::string& err) {
    const Family f = family(model);
    const std::string exe = engineExe(f), path = modelPath(model);
    if (exe.empty()) { err = "the engine for this model is not installed yet: open Settings and download it"; return false; }
    if (!sys::exists(path)) { err = "the model file is not there"; return false; }
    if (endsWith(sys::lower(path), ".gguf")) {
        const GgufInfo g = readGguf(path);
        if (!g.ok || g.arch.rfind("inkling2", 0) != 0) {
            err = "this file cannot run here: STRATA reads Inkling-2-Mini .gguf files and its own .strata packs";
            return false;
        }
    }
    const std::string vision = visionFor(model);
    Settings& st = Settings::get();
    // the cache is small for these models: 64 K unless a size is set
    const int context = st.num("context") > 0 ? st.num("context") : std::min(65536, std::max(8192, st.num("context_max")));
    const bool fast = st.str("strata_fast") != "off";
    std::vector<std::string> args = {"--serve"};
    if (f == Family::Qwen4) {
        const std::string ple = beside(path, "-ple-", ".gguf", "q8"), mtp = beside(path, "-mtp", ".strata");
        if (ple.empty()) { err = "the lookup table (…-PLE-….gguf) is missing next to the pack"; return false; }
        args.insert(args.end(), {"--model", path, "--ple-gguf", ple, "--max-ctx", std::to_string(context), "--device", "0", "--kv", "int8",
                                 "--vram-reserve-mib", std::to_string(std::max(0, st.num("strata_reserve")))});
        // measured on a 12 GB card: a small pack mostly fits on it, so room for experts counts for more than big chunks,
        // and two drafts pay off; with the large packs it is the other way round
        const bool small = sys::fileSize(path) < 16ull << 30;
        const int chunk = st.num("strata_chunk") > 0 ? st.num("strata_chunk") : (small ? 256 : 1024);
        const int spec = st.num("strata_spec") > 0 ? st.num("strata_spec") : (small ? 2 : 1);
        args.insert(args.end(), {"--chunk", std::to_string(std::max(64, std::min(4096, chunk)))});
        if (!mtp.empty() && st.str("strata_mtp") != "off") args.insert(args.end(), {"--mtp", mtp, "--spec", std::to_string(std::min(8, spec))});
        if (!vision.empty()) args.insert(args.end(), {"--vision", modelPath(vision)});
        // Locking the 20 GB lookup table in memory takes most of a load. With plenty of memory it is left to the file
        // cache instead: it stays there while the model is away for a picture, and loading again takes seconds
        const bool cached = plentyOfRam();
        if (cached) args.insert(args.end(), {"--ple-io", "mmap"});
        // the engine learns which experts get used; keep that with the app, not in the user's profile folder
        const std::string usage = sys::join(sys::dataDir(), "strata\\usage");
        sys::makeDirs(usage);
        args.insert(args.end(), {"--usage-profile", sys::join(usage, sys::fileName(path) + ".bin")});
        // a second slot keeps the other conversation read while a task and a chat take turns
        const int slots = std::max(1, std::min(4, st.num("strata_slots")));
        if (slots > 1) args.insert(args.end(), {"--parallel", std::to_string(slots)});
    } else {
        args.insert(args.end(), {"--native", path, "--max-context", std::to_string(context)});
        if (!vision.empty()) args.insert(args.end(), {"--vision", modelPath(vision)});
        if (fast) args.push_back("--turbo");                  // answers differ very slightly
    }
    std::string extra = st.str("strata_args");              // for tuning: added as they are, split at blanks
    for (size_t p = 0; p < extra.size();) {
        const size_t e = std::min(extra.find(' ', p), extra.size());
        if (e > p) args.push_back(extra.substr(p, e - p));
        p = e + 1;
    }
    if (!loadTokenizer(model, err)) return false;
    sys::makeDirs(sys::join(sys::dataDir(), "logs"));
    std::string line = "engine: " + sys::fileName(exe);
    for (auto& a : args) line += " " + a;
    sys::log(line);
    if (!job_) {                                     // the engine ends together with this app, however it ends
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &li, sizeof li);
    }
    warmCache(model);
    if (f == Family::Qwen4) SetEnvironmentVariableW(L"STRATA_NV_Q4", fast ? L"1" : L"0");   // ignored where it does not fit
    const bool started = strata_.start(exe, args, sys::join(sys::dataDir(), "logs\\strata.log"), job_, abort_, err);
    SetEnvironmentVariableW(L"STRATA_NV_Q4", nullptr);
    if (!started) return false;
    sys::log("engine ready: " + strata_.info());
    std::lock_guard<std::mutex> g(m_);
    family_ = f;
    running_ = true;
    const size_t at = strata_.info().find("batch_slots=");
    slots_.assign(at == std::string::npos ? 1 : std::max(1, atoi(strata_.info().c_str() + at + 12)), Slot());
    info_.context = strata_.context() > 0 ? strata_.context() : context;
    info_.parallel = 1;
    info_.backend = "strata";
    info_.device = "CUDA0";
    // the Inkling engine says whether the picture reader started
    info_.vision = !vision.empty() && (f == Family::Qwen4 || strata_.info().find("images=1") != std::string::npos);
    return true;
}

namespace {
thread_local int t_had = 0;
thread_local std::function<void(bool)> t_waiting;
thread_local bool t_beside = false;
}
void Engine::setTurn(int had, bool beside, std::function<void(bool)> waiting) { t_had = had; t_beside = beside; t_waiting = std::move(waiting); }

// The slot that has read the start of this prompt already. A new conversation takes the first one, which writes the
// fastest, unless another answer is under way: then the one used longest ago, so that the other one's stays.
int Engine::slotFor(const std::vector<int>& ids) {
    int best = -1;
    size_t most = 0;
    for (size_t k = 0; k < slots_.size(); k++) {
        const std::vector<int>& h = slots_[k].held;
        const size_t n = h.empty() ? 0 : h.size() - 1;          // the last token written is not read yet
        if (n > most && n <= ids.size() && std::equal(h.begin(), h.begin() + n, ids.begin())) { best = (int)k; most = n; }
    }
    if (best >= 0) return best;
    if (!t_beside) return 0;
    size_t old = 0;
    for (size_t k = 1; k < slots_.size(); k++) if (slots_[k].used < slots_[old].used) old = k;
    return (int)old;
}

Reply Engine::chatNow(const Json& messages, const Json& tools, const std::string& reasoning, int maxTokens, const std::atomic<bool>& cancel,
                      const std::function<void(const Delta&)>& onDelta) {
    Reply r;
    if (!turn_.take(t_had, cancel, t_waiting)) { r.cancelled = true; return r; }
    struct Give { Turns* t; void now() { if (t) t->give(); t = nullptr; } ~Give() { now(); } } given{&turn_};
    if (cancel) { r.cancelled = true; return r; }
    const bool qwen = family_ == Family::Qwen4;
    const std::string effort = qwen ? qwen4::effortFor(reasoning) : inkling::effortFor(reasoning);
    qwen4::Prompt p;
    if (!(qwen ? qwen4::prompt(tok_, messages, tools, effort, p, r.error) : inkling::prompt(tok_, messages, tools, effort, p, r.error))) return r;
    const int context = info().context;
    if ((int)p.ids.size() + 16 >= context) { r.error = "the conversation is longer than the context"; return r; }

    // pictures travel as files
    std::vector<std::string> images;
    const std::string tmp = sys::join(sys::dataDir(), "tmp");
    sys::makeDirs(tmp);
    for (auto& url : p.images) {
        const size_t comma = url.find(',');
        const std::string ext = url.find("image/png") != std::string::npos ? ".png" : url.find("image/webp") != std::string::npos ? ".webp"
                              : url.find("image/bmp") != std::string::npos ? ".bmp" : url.find("image/gif") != std::string::npos ? ".gif" : ".jpg";
        const std::string file = sys::join(tmp, "picture-" + sys::randomHex(6) + ext);
        if (comma == std::string::npos || !sys::writeFile(file, unbase64(url.substr(comma + 1)))) { r.error = "a picture cannot be prepared"; return r; }
        images.push_back(file);
    }

    strata::Sampling s;                                     // the model makers' settings
    if (qwen) { if (effort == "off") { s.temperature = 0.7; s.topP = 0.8; s.presence = 1.5; } }
    else { s.temperature = 0.8; s.topP = 0.95; s.topK = 40; s.minP = 0.05; }
    const int room = context - (int)p.ids.size() - 1;
    const int most = maxTokens > 0 ? std::min(maxTokens, room) : room;
    qwen4::Reader qwenReader(tok_, tools, effort != "off");
    inkling::Reader inkReader(tok_);
    int generated = 0;
    const double started = sys::now();
    // Thinking that never ends (a line of nonsense, say) is cut off: the answer is then made again without thinking.
    const int thinkLimit = effort == "off" ? 0 : effort == "low" ? 3000 : effort == "high" ? 8000 : 16000;
    int thoughtTokens = 0;
    bool answering = false, thoughtTooLong = false;
    std::atomic<bool> halt{false}, over{false};
    std::thread mirror([&] { while (!over) { if (cancel) halt = true; std::this_thread::sleep_for(std::chrono::milliseconds(40)); } });
    // pictures are read by the first slot only
    const int slot = images.empty() && !slots_.empty() ? slotFor(p.ids) : 0;
    std::vector<int> written = p.ids;
    const strata::Stats st = strata_.generate(p.ids, images, most, s, halt,
        [&](int id) {
            generated++;
            written.push_back(id);
            Delta d;
            if (qwen) qwenReader.add(id, d.text, d.reasoning, d.tool); else inkReader.add(id, d.text, d.reasoning, d.tool);
            if (!d.text.empty() || d.tool) answering = true;
            if (!d.reasoning.empty()) thoughtTokens++;
            if (thinkLimit && !answering && thoughtTokens > thinkLimit && !cancel) { thoughtTooLong = true; halt = true; }
            if (!d.text.empty() || !d.reasoning.empty() || d.tool) onDelta(d);
        },
        [&](int done, int total) { Delta d; d.promptDone = done; d.promptTotal = total; onDelta(d); }, slot);
    if (slot < (int)slots_.size()) { slots_[slot].held = std::move(written); slots_[slot].used = ++uses_; }
    over = true; mirror.join();
    for (auto& f : images) sys::removeFile(f);
    if (thoughtTooLong && !cancel) {
        sys::log("thinking went past " + std::to_string(thinkLimit) + " tokens, answering again without it");
        given.now();
        Reply again = chatNow(messages, tools, "none", maxTokens, cancel, onDelta);
        again.tokens += generated;
        return again;
    }
    {
        Delta d;
        if (qwen) qwenReader.finish(d.text, d.reasoning); else inkReader.finish(d.text, d.reasoning);
        d.text = sys::toUtf8(d.text); d.reasoning = sys::toUtf8(d.reasoning);
        if (!d.text.empty() || !d.reasoning.empty()) onDelta(d);
    }
    r.tokens = st.generated ? st.generated : generated;
    r.promptTokens = (int)p.ids.size();
    r.tokensPerSecond = st.decodeMs > 0 ? (std::max(0, r.tokens - 1)) * 1000.0 / st.decodeMs : 0;
    for (auto& call : qwen ? qwenReader.calls : inkReader.calls) {
        ToolCall c;
        c.id = "call_" + sys::randomHex(6); c.name = call.name; c.args = call.arguments;
        r.calls.push_back(c);
    }
    r.cancelled = cancel || st.finish == "cancel";
    r.ok = st.ok && !r.cancelled;
    r.error = st.error;
    r.finish = !r.calls.empty() ? "tool_calls" : st.finish;
    // with several slots the engine does not count its drafts
    const std::string drafts = slots_.size() > 1 ? "" : ", drafts " + std::to_string(st.draftsTaken) + " of " + std::to_string(st.draftsOffered);
    char b[220];
    snprintf(b, sizeof b, "answer%s: prompt %d (%d kept) in %.0f ms, %d tokens at %.1f per second%s, %.1f s", slot ? " (slot 2)" : "", st.prompt, st.reused,
             st.promptMs, st.generated, r.tokensPerSecond, drafts.c_str(), sys::now() - started);
    sys::log(b);
    return r;
}
