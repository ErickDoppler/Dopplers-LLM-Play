// The part of Engine that runs .strata packs with STRATA's engine instead of llama.cpp.
#include "core/engine.h"
#include "core/settings.h"
#include "util/sys.h"
#include <algorithm>
#include <cstdio>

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

bool Engine::isStrata(const std::string& model) { return endsWith(sys::lower(model), ".strata"); }

std::string Engine::strataExe() {
    const std::string dir = sys::join(sys::dataDir(), "strata\\engine");
    std::vector<std::string> files;
    sys::listFiles(dir, files, 3);
    for (auto& f : files) {
        const std::string n = sys::lower(sys::fileName(f));
        if (n == "strata-q4-lite.exe") return sys::join(dir, f);
    }
    return "";
}

std::string Engine::strataVision(const std::string& model) {
    const std::string v = beside(modelPath(model), "-vision", ".strata");
    return v;
}

bool Engine::launchStrata(const std::string& model, std::string& err) {
    const std::string exe = strataExe(), pack = modelPath(model);
    if (exe.empty()) { err = "the STRATA engine is not installed (DATA\\strata\\engine)"; return false; }
    const std::string ple = beside(pack, "-ple-", ".gguf", "q8"), mtp = beside(pack, "-mtp", ".strata"),
                      vision = strataVision(model), tokenizer = sys::join(folderOf(pack), "tokenizer\\tokenizer.json");
    if (ple.empty()) { err = "the lookup table (…-PLE-….gguf) is missing next to the pack"; return false; }
    if (tokFor_ != tokenizer) {
        if (!tok_.load(tokenizer, err)) return false;
        tokFor_ = tokenizer;
    }
    Settings& st = Settings::get();
    // the cache is small for this model (about 10 KB per token): 64 K unless a size is set
    int context = st.num("context") > 0 ? st.num("context") : std::min(65536, std::max(8192, st.num("context_max")));
    std::vector<std::string> args = {"--serve", "--model", pack, "--ple-gguf", ple, "--max-ctx", std::to_string(context),
                                     "--device", "0", "--kv", "int8", "--vram-reserve-mib", std::to_string(std::max(0, st.num("strata_reserve")))};
    // measured on a 12 GB card: a small pack mostly fits on it, so room for experts counts for more than big chunks,
    // and two drafts pay off; with the large packs it is the other way round
    const bool small = sys::fileSize(pack) < 16ull << 30;
    const int chunk = st.num("strata_chunk") > 0 ? st.num("strata_chunk") : (small ? 256 : 1024);
    const int spec = st.num("strata_spec") > 0 ? st.num("strata_spec") : (small ? 2 : 1);
    args.insert(args.end(), {"--chunk", std::to_string(std::max(64, std::min(4096, chunk)))});
    if (!mtp.empty() && st.str("strata_mtp") != "off") args.insert(args.end(), {"--mtp", mtp, "--spec", std::to_string(std::min(8, spec))});
    if (!vision.empty()) args.insert(args.end(), {"--vision", vision});
    // the engine learns which experts get used; keep that with the app, not in the user's profile folder
    const std::string usage = sys::join(sys::dataDir(), "strata\\usage");
    sys::makeDirs(usage);
    args.insert(args.end(), {"--usage-profile", sys::join(usage, sys::fileName(pack) + ".bin")});
    std::string extra = st.str("strata_args");              // for tuning: added as they are, split at blanks
    for (size_t p = 0; p < extra.size();) {
        const size_t e = std::min(extra.find(' ', p), extra.size());
        if (e > p) args.push_back(extra.substr(p, e - p));
        p = e + 1;
    }
    sys::makeDirs(sys::join(sys::dataDir(), "logs"));
    std::string line = "strata:";
    for (auto& a : args) line += " " + a;
    sys::log(line);
    if (!job_) {                                     // the engine ends together with this app, however it ends
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &li, sizeof li);
    }
    const bool fast = st.str("strata_fast") != "off";       // the engine ignores it on cards it does not fit
    SetEnvironmentVariableW(L"STRATA_NV_Q4", fast ? L"1" : L"0");
    const bool started = strata_.start(exe, args, sys::join(sys::dataDir(), "logs\\strata.log"), job_, abort_, err);
    SetEnvironmentVariableW(L"STRATA_NV_Q4", nullptr);
    if (!started) return false;
    sys::log("strata ready: " + strata_.info());
    std::lock_guard<std::mutex> g(m_);
    strataOn_ = true;
    info_.context = strata_.context() > 0 ? strata_.context() : context;
    info_.parallel = 1;
    info_.backend = "strata";
    info_.device = "CUDA0";
    info_.vision = !vision.empty();
    return true;
}

Reply Engine::chatStrata(const Json& messages, const Json& tools, const std::string& reasoning, int maxTokens, const std::atomic<bool>& cancel,
                         const std::function<void(const Delta&)>& onDelta) {
    Reply r;
    std::lock_guard<std::mutex> one(strataTurn_);          // the engine answers one request at a time
    if (cancel) { r.cancelled = true; return r; }
    const std::string effort = qwen4::effortFor(reasoning);
    qwen4::Prompt p;
    if (!qwen4::prompt(tok_, messages, tools, effort, p, r.error)) return r;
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
    if (effort == "off") { s.temperature = 0.7; s.topP = 0.8; s.presence = 1.5; }
    const int room = context - (int)p.ids.size() - 1;
    const int most = maxTokens > 0 ? std::min(maxTokens, room) : room;
    qwen4::Reader reader(tok_, tools, effort != "off");
    int generated = 0;
    const double started = sys::now();
    double firstAt = 0;
    auto push = [&](Delta& d) {
        d.text = sys::toUtf8(d.text); d.reasoning = sys::toUtf8(d.reasoning);
        onDelta(d);
    };
    const strata::Stats st = strata_.generate(p.ids, images, most, s, cancel,
        [&](int id) {
            if (!firstAt) firstAt = sys::now();
            generated++;
            Delta d;
            reader.add(id, d.text, d.reasoning, d.tool);
            if (!d.text.empty() || !d.reasoning.empty() || d.tool) onDelta(d);
        },
        [&](int done, int total) { Delta d; d.promptDone = done; d.promptTotal = total; onDelta(d); });
    for (auto& f : images) sys::removeFile(f);
    {
        Delta d;
        reader.finish(d.text, d.reasoning);
        if (!d.text.empty() || !d.reasoning.empty()) push(d);
    }
    r.tokens = st.generated ? st.generated : generated;
    r.promptTokens = (int)p.ids.size();
    r.tokensPerSecond = st.decodeMs > 0 ? (std::max(0, r.tokens - 1)) * 1000.0 / st.decodeMs : 0;
    for (size_t i = 0; i < reader.calls.size(); i++) {
        ToolCall c;
        c.id = "call_" + sys::randomHex(6); c.name = reader.calls[i].name; c.args = reader.calls[i].arguments;
        r.calls.push_back(c);
    }
    r.cancelled = cancel || st.finish == "cancel";
    r.ok = st.ok && !r.cancelled;
    r.error = st.error;
    r.finish = !r.calls.empty() ? "tool_calls" : st.finish;
    char b[220];
    snprintf(b, sizeof b, "strata: prompt %d (%d kept) in %.0f ms, %d tokens at %.1f per second, drafts %d of %d, %.1f s", st.prompt, st.reused,
             st.promptMs, st.generated, r.tokensPerSecond, st.draftsTaken, st.draftsOffered, sys::now() - started);
    sys::log(b);
    return r;
}
