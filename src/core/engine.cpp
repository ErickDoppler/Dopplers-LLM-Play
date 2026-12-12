// Which model, when it is loaded and who may use it. Starting the engine and answering: engine_strata.cpp.
#include "core/engine.h"
#include "core/gguf.h"
#include "core/gpumon.h"
#include "core/settings.h"
#include "util/sys.h"
#include <algorithm>
#include <cstdio>

namespace {
const char* kDefaultModel = "Inkling-2-Mini-IQ4_NL.gguf";

bool endsWith(const std::string& s, const char* e) {
    const size_t n = strlen(e);
    return s.size() >= n && s.compare(s.size() - n, n, e) == 0;
}
}  // namespace

Engine& Engine::get() { static Engine e; return e; }
Engine::~Engine() { warmStop_ = true; stop(); if (testThread_.joinable()) testThread_.join(); if (warm_.joinable()) warm_.join(); }

std::vector<std::string> Engine::models() {
    std::vector<std::string> all, out;
    sys::listFiles(sys::modelDir(), all, 4);
    for (auto& f : all) {
        const std::string l = sys::lower(f), n = sys::lower(sys::fileName(f));
        const bool pack = endsWith(l, ".strata");
        if (!pack && !endsWith(l, ".gguf")) continue;
        // picture readers, draft files and lookup tables are not models of their own
        if (n.find("-vision") != std::string::npos || n.find("-mtp") != std::string::npos || n.find("-ple-") != std::string::npos) continue;
        if (n.rfind("mmproj", 0) == 0 || n.rfind("imatrix", 0) == 0 || n.rfind("dspark", 0) == 0) continue;
        if (l.rfind("sd/", 0) == 0 || l.rfind("loras/", 0) == 0 || l.rfind("sd\\", 0) == 0 || l.rfind("loras\\", 0) == 0) continue;
        out.push_back(f);
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {   // Qwen4 first in every list
        const bool qa = family(a) == Family::Qwen4, qb = family(b) == Family::Qwen4;
        return qa != qb ? qa : a < b;
    });
    return out;
}

std::string Engine::modelPath(const std::string& model) {
    const bool absolute = (model.size() > 2 && model[1] == ':') || model.rfind("\\\\", 0) == 0;
    return absolute ? model : sys::join(sys::modelDir(), model);
}

Engine::Family Engine::family(const std::string& model) {
    const std::string n = sys::lower(sys::fileName(model));
    return endsWith(n, ".strata") && n.find("qwen4") != std::string::npos ? Family::Qwen4 : Family::Inkling;
}

std::string Engine::chosenModel() {
    const std::string set = Settings::get().str("model");
    if (!set.empty() && sys::exists(modelPath(set)) && !sys::isDir(modelPath(set))) return set;
    auto m = models();
    if (!engineExe(Family::Qwen4).empty()) for (auto& f : m) if (family(f) == Family::Qwen4) return f;
    for (auto& f : m) if (sys::lower(f) == sys::lower(kDefaultModel)) return f;
    return m.empty() ? "" : m[0];
}

// Visitors get the model chosen for them: by default the standard one, so that a change of the owner's model
// does not reach them unasked.
std::string Engine::modelFor(bool anonymous) {
    if (!anonymous) return chosenModel();
    const std::string set = Settings::get().str("anonymous_model");
    if (set == "same") return chosenModel();
    if (!set.empty()) return sys::exists(modelPath(set)) && !sys::isDir(modelPath(set)) ? set : std::string();
    for (auto& f : models()) if (sys::lower(f) == sys::lower(kDefaultModel)) return f;
    return chosenModel();
}

// The picture reader (a .strata file): the one chosen in the settings (or being tested), else the one of the model's
// family next to the model, or for a model elsewhere, in MODEL.
std::string Engine::visionFor(const std::string& model) {
    std::string set;
    if (testing_ && model == testModel_) set = testVision_;
    else if (model == chosenModel()) set = Settings::get().str("vision");
    if (endsWith(sys::lower(set), ".strata") && sys::exists(modelPath(set))) return set;
    const std::string want = family(model) == Family::Qwen4 ? "qwen4" : "inkling";
    const std::string prefix = model.substr(0, model.size() - sys::fileName(model).size());   // folder as written, with the slash
    for (const std::string& folder : {prefix, std::string()}) {
        std::vector<std::string> all;
        sys::listFiles(folder.empty() ? sys::modelDir() : modelPath(folder.substr(0, folder.size() - 1)), all, 0);
        std::sort(all.begin(), all.end());
        for (auto& f : all) {
            const std::string n = sys::lower(f);
            if (endsWith(n, ".strata") && n.find("-vision") != std::string::npos && n.find(want) != std::string::npos) return folder + f;
        }
    }
    return "";
}

std::vector<Device> Engine::devices() {
    std::lock_guard<std::mutex> g(devM_);
    if (devicesAt_ && sys::now() - devicesAt_ < 60) return devices_;
    devicesAt_ = sys::now();
    devices_.clear();
    wchar_t sysdir[MAX_PATH];
    GetSystemDirectoryW(sysdir, MAX_PATH);
    const std::string dir = sys::narrow(sysdir), smi = dir + "\\nvidia-smi.exe";
    std::string out;
    unsigned long code = 1;
    if (!sys::exists(smi) || !sys::runCapture(smi, "--query-gpu=name,memory.total,memory.free --format=csv,noheader,nounits", dir, out, code, 20000) || code != 0)
        return devices_;
    for (size_t p = 0; p < out.size();) {
        size_t e = out.find('\n', p);
        if (e == std::string::npos) e = out.size();
        const std::string line = sys::trim(out.substr(p, e - p));
        p = e + 1;
        const size_t b = line.rfind(','), a = b == std::string::npos ? b : line.rfind(',', b - 1);
        if (a == std::string::npos) continue;
        Device d;
        d.id = "CUDA" + std::to_string(devices_.size());
        d.name = sys::trim(line.substr(0, a));
        d.totalMiB = strtoull(line.c_str() + a + 1, nullptr, 10);
        d.freeMiB = strtoull(line.c_str() + b + 1, nullptr, 10);
        devices_.push_back(d);
    }
    return devices_;
}

void Engine::loader(std::string model) {
    const double t0 = sys::now();
    std::string err;
    const bool ok = launch(model, err);
    if (!ok) sys::log("engine failed: " + err);
    std::lock_guard<std::mutex> g(m_);
    info_.phase = ok ? "ready" : (abort_ ? "stopped" : "failed");
    info_.error = ok || abort_ ? "" : err;
    info_.loadSeconds = sys::now() - t0;
}

bool Engine::startTest(const std::string& model, const std::string& vision, std::string& err) {
    std::lock_guard<std::mutex> t(testStart_);
    if (testing_) { err = "a test is already running"; return false; }
    if (model.empty()) { err = "type the model file first"; return false; }
    if (testThread_.joinable()) testThread_.join();
    {
        std::lock_guard<std::mutex> g(m_);
        test_ = TestState(); test_.running = true; test_.stage = "reading the file"; test_.path = modelPath(model);
    }
    testCancel_ = false; testModel_ = model; testVision_ = vision; testing_ = true;
    testThread_ = std::thread([this, model, vision] { runTest(model, vision); });
    return true;
}

TestState Engine::testState() { std::lock_guard<std::mutex> g(m_); return test_; }

void Engine::runTest(const std::string& model, const std::string& vision) {
    auto stage = [&](const std::string& s) { std::lock_guard<std::mutex> g(m_); test_.stage = s; };
    auto finish = [&](bool ok, const std::string& result) {
        halt();                                              // the chosen model loads again with the next message
        std::lock_guard<std::mutex> g(m_);
        test_.running = false; test_.ok = ok && !testCancel_;
        test_.result = testCancel_ ? std::string("The test was stopped.") : result;
        testing_ = false;
    };
    const std::string path = modelPath(model), lower = sys::lower(path);
    if (!sys::exists(path) || sys::isDir(path)) return finish(false, "There is no such file.");
    if (!endsWith(lower, ".gguf") && !endsWith(lower, ".strata")) return finish(false, "This is not a model file (.gguf or .strata).");
    if (!vision.empty() && !sys::exists(modelPath(vision))) return finish(false, "There is no such vision file.");
    const unsigned long long bytes = sys::fileSize(path);
    const std::string about = sys::fileName(path) + " (" + sys::humanSize(bytes) + ")";
    if (engineExe(family(model)).empty()) return finish(false, about + ": the engine for it is not installed yet. Download it below first.");
    stage("loading " + about);
    halt();
    startModel(model);
    for (;;) {
        const EngineInfo i = info();
        if (i.phase == "ready") break;
        if (testCancel_) return finish(false, "");
        if (i.phase != "starting") return finish(false, about + ": " + (i.error.empty() ? "the engine did not start" : i.error) + ".");
        Sleep(200);
    }
    const EngineInfo i = info();
    stage("asking a short question");
    Json msgs = Json::array(), u = Json::object();
    u["role"] = "user"; u["content"] = "Reply with the single word OK."; msgs.push(u);
    std::string answer;
    const Reply r = chatNow(msgs, Json::array(), "none", 400, testCancel_, [&](const Delta& d) { answer += d.text + d.reasoning; });
    if (!r.ok) return finish(false, about + " loads, but cannot answer: " + r.error);
    if (sys::trim(answer).empty()) return finish(false, about + " loads, but its answer is empty.");
    char b[200];
    snprintf(b, sizeof b, " loads in %.0f s, context %d K, %.1f tokens per second, pictures: %s.",
             i.loadSeconds, i.context / 1024, r.tokensPerSecond, i.vision ? "yes" : "no");
    finish(true, about + b);
}

void Engine::start() {
    if (!testing_ && !lent_) startModel(chosenModel());
}

void Engine::startModel(const std::string& model) {
    std::lock_guard<std::mutex> s(startStop_);
    {
        std::lock_guard<std::mutex> g(m_);
        if (info_.phase == "starting" || info_.phase == "ready") return;
        info_ = EngineInfo();
        if (model.empty()) { info_.phase = "failed"; info_.error = "there is no model yet: open Settings and download one"; return; }
        info_.phase = "starting"; info_.model = model;
    }
    if (th_.joinable()) th_.join();
    abort_ = false;
    th_ = std::thread([this, model] { loader(model); });
}

void Engine::stop() {
    if (testing_) testCancel_ = true;
    { std::lock_guard<std::mutex> g(lendMutex_); reload_.clear(); }   // asked to stop: not to be loaded again
    halt();
}

bool Engine::plentyOfRam() {
    MEMORYSTATUSEX ms = {sizeof ms};
    return GlobalMemoryStatusEx(&ms) && ms.ullTotalPhys >= 60ull << 30;   // a 64 GB PC reports a little less
}

// Reads the file once, from the first byte to the last, so that Windows keeps it in memory. It goes on while the model
// comes and goes: only a read that is already running is not started again.
void Engine::warm(const std::string& file) {
    if (file.empty() || warming_.exchange(true)) return;
    if (warm_.joinable()) warm_.join();                       // the one that has finished
    warm_ = std::thread([this, file] {
        HANDLE f = CreateFileW(sys::widen(file).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            std::vector<char> buffer(8 << 20);
            DWORD n = 0;
            while (!warmStop_ && ReadFile(f, buffer.data(), (DWORD)buffer.size(), &n, nullptr) && n) {}
            CloseHandle(f);
        }
        warming_ = false;
    });
}

void Engine::halt() {
    std::lock_guard<std::mutex> s(startStop_);
    abort_ = true;
    if (th_.joinable()) th_.join();
    running_ = false;
    strata_.stop();
    std::lock_guard<std::mutex> g(m_);
    info_ = EngineInfo();
}

EngineInfo Engine::info() {
    std::lock_guard<std::mutex> g(m_);
    if (info_.phase == "ready" && running_ && !strata_.alive()) {
        info_.phase = "failed"; info_.error = "the engine stopped unexpectedly (see DATA\\logs\\strata.log)"; running_ = false;
    }
    return info_;
}

bool Engine::acquire(const std::string& model, bool priority, const std::atomic<bool>& cancel) {
    bool counted = false;                       // this caller is one of the priorityWaiting_
    for (;;) {
        {
            std::lock_guard<std::mutex> g(lendMutex_);
            // a model test or a picture borrows the engine; visitors also step back while somebody with priority waits
            if (!lent_ && !testing_ && (answering_ == 0 || heldModel_ == model) && (priority || priorityWaiting_ == 0)) {
                answering_++; heldModel_ = model;
                if (counted) priorityWaiting_--;
                return true;
            }
            if (priority && !counted) { priorityWaiting_++; counted = true; }
            if (cancel) { if (counted) priorityWaiting_--; return false; }
        }
        Sleep(100);
    }
}

bool Engine::ensure(const std::string& model, const std::atomic<bool>& cancel, std::string& err) {
    {
        std::lock_guard<std::mutex> s(switch_);              // two answers must not both change the model
        const EngineInfo i = info();
        const bool running = i.phase == "ready" || i.phase == "starting";
        if (running && i.model != model) { sys::log("changing the model to " + model); halt(); }
        if (!running || i.model != model) startModel(model);
    }
    for (;;) {
        const EngineInfo i = info();
        if (i.phase == "ready") return true;
        if (i.phase != "starting") { err = i.error.empty() ? "the model was stopped" : i.error; return false; }
        if (cancel) { err = "cancelled"; return false; }
        Sleep(100);
    }
}

bool Engine::prepare(const std::string& model, bool priority, const std::atomic<bool>& cancel, EngineInfo& loaded, std::string& err) {
    if (model.empty() && !priority) { err = "the model chosen for anonymous visitors is not there"; return false; }
    if (!acquire(model, priority, cancel)) { err = "cancelled"; return false; }
    const bool ok = ensure(model, cancel, err);
    if (ok) loaded = info();
    release();
    return ok;
}

Engine::Loan::~Loan() { if (engine) engine->giveBack(); }

void Engine::giveBack() {
    std::string model;
    { std::lock_guard<std::mutex> g(lendMutex_); model.swap(reload_); }
    if (!model.empty() && !closing_) startModel(model);      // in the background: the next answer need not wait for it
    lent_ = false;
}

bool Engine::lend(Loan& loan, const std::atomic<bool>& cancel) {
    for (;;) {
        {
            std::lock_guard<std::mutex> g(lendMutex_);
            if (!lent_ && !testing_ && answering_ == 0) { lent_ = true; break; }
        }
        if (cancel) return false;
        Sleep(200);
    }
    loan.engine = this;
    const EngineInfo before = info();
    halt();
    if (plentyOfRam() && (before.phase == "ready" || before.phase == "starting")) {
        std::lock_guard<std::mutex> g(lendMutex_);
        reload_ = before.model;
    }
    return true;
}

// An answer: waits while the engine is lent, loads it again when needed, and records how much the graphics was used.
Reply Engine::chat(const std::string& model, bool priority, const Json& messages, const Json& tools, const std::string& reasoning,
                   int maxTokens, const std::atomic<bool>& cancel, const std::function<void(const Delta&)>& onDelta) {
    if (model.empty() && !priority) { Reply r; r.error = "the model chosen for anonymous visitors is not there"; return r; }
    if (!acquire(model, priority, cancel)) { Reply r; r.cancelled = true; return r; }
    Reply r;
    std::string err;
    if (!ensure(model, cancel, err)) { r.error = err; r.cancelled = cancel; }
    else {
        const EngineInfo i = info();
        const DWORD pid = strata_.pid();
        GpuWatch watch;
        if (pid) watch.start(pid);
        r = chatNow(messages, tools, reasoning, maxTokens, cancel, onDelta);
        watch.stop();
        if (pid) {
            const double peak = watch.peakUse();
            char b[200];
            snprintf(b, sizeof b, "answer on %s: %d tokens, %.1f per second", i.device.c_str(), r.tokens, r.tokensPerSecond);
            std::string line = sys::timestamp() + " " + b + "\r\n" + watch.summary();
            if (peak >= 0 && peak < 15 && r.tokens > 40) line += "WARNING: the graphics adapter stayed idle.\r\n";
            const std::string file = sys::join(sys::dataDir(), "logs\\gpu.log");
            if (sys::fileSize(file) > 2000000) sys::removeFile(file);
            if (sys::fileSize(file) == 0) line = "graphics adapters:\r\n" + gpumon::adapters() + "\r\n" + line;
            if (FILE* f = _wfopen(sys::widen(file).c_str(), L"ab")) { fwrite(line.data(), 1, line.size(), f); fclose(f); }
        }
    }
    release();
    return r;
}
