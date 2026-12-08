#include "core/engine.h"
#include "core/download.h"
#include "core/gguf.h"
#include "core/gpumon.h"
#include "core/loras.h"
#include "core/settings.h"
#include "util/sys.h"
#include <ws2tcpip.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {
const char* kDefaultModel = "Inkling-2-Mini-IQ4_NL.gguf";

std::string serverExe() { return sys::join(sys::runtimeDir(), "llama-server.exe"); }
std::string engineLog() { return sys::join(sys::dataDir(), "logs\\engine.log"); }

int freePort() {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int port = 0, n = sizeof a;
    if (s != INVALID_SOCKET && bind(s, (sockaddr*)&a, sizeof a) == 0 && getsockname(s, (sockaddr*)&a, &n) == 0) port = ntohs(a.sin_port);
    if (s != INVALID_SOCKET) closesocket(s);
    return port;
}

SOCKET connectLocal(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return s;
    sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons((u_short)port);
    if (connect(s, (sockaddr*)&a, sizeof a) != 0) { closesocket(s); return INVALID_SOCKET; }
    return s;
}

bool sendAll(SOCKET s, const std::string& d) {
    size_t off = 0;
    while (off < d.size()) {
        int n = send(s, d.data() + off, (int)std::min<size_t>(d.size() - off, 1 << 20), 0);
        if (n <= 0) return false;
        off += n;
    }
    return true;
}

// the last lines of the engine log that say what went wrong
std::string logProblem() {
    std::string text;
    if (!sys::readFile(engineLog(), text)) return "";
    if (text.size() > 20000) text = text.substr(text.size() - 20000);
    std::string found;
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        std::string line = sys::trim(text.substr(p, e - p)), l = sys::lower(line);
        p = e + 1;
        if (l.find("error") != std::string::npos || l.find("failed") != std::string::npos) {
            if (found.empty()) found = line;       // the first complaint is usually the cause
        }
    }
    return found.size() > 300 ? found.substr(0, 300) : found;
}
}  // namespace

Engine& Engine::get() { static Engine e; return e; }
Engine::~Engine() { stop(); if (testThread_.joinable()) testThread_.join(); }

bool Engine::installed() { return sys::exists(serverExe()); }

std::vector<std::string> Engine::models() {
    std::vector<std::string> all, out;
    sys::listFiles(sys::modelDir(), all, 4);
    for (auto& f : all) {
        std::string l = sys::lower(f), n = sys::lower(sys::fileName(f));
        if (isStrata(f)) {                                            // a pack, not its draft or picture file
            if (n.find("-mtp") == std::string::npos && n.find("-vision") == std::string::npos) out.push_back(f);
            continue;
        }
        if (l.size() < 5 || l.compare(l.size() - 5, 5, ".gguf") != 0) continue;
        if (n.find("-ple-") != std::string::npos) continue;            // the lookup table of a pack
        if (n.rfind("mmproj", 0) == 0 || n.rfind("imatrix", 0) == 0 || n.rfind("dspark", 0) == 0) continue;
        if (l.rfind("sd/", 0) == 0 || l.rfind("loras/", 0) == 0) continue;   // image models and adapters
        size_t k = n.find("-of-");                                   // split models: list the first part only
        if (k != std::string::npos && k >= 5 && n.compare(k - 5, 5, "00001") != 0) continue;
        out.push_back(f);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string Engine::modelPath(const std::string& model) {
    const bool absolute = (model.size() > 2 && model[1] == ':') || model.rfind("\\\\", 0) == 0;
    return absolute ? model : sys::join(sys::modelDir(), model);
}

std::string Engine::chosenModel() {
    const std::string set = Settings::get().str("model");
    if (!set.empty() && sys::exists(modelPath(set)) && !sys::isDir(modelPath(set))) return set;
    auto m = models();
    if (!strataExe().empty()) for (auto& f : m) if (isStrata(f)) return f;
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

// The vision file chosen in the settings (or being tested), else a matching mmproj file next to the model.
std::string Engine::visionFor(const std::string& model) {
    std::string set;
    if (testing_ && model == testModel_) set = testVision_;
    else if (model == chosenModel()) set = Settings::get().str("mmproj");
    if (isStrata(model)) {                                  // the pack's own picture reader
        const std::string v = strataVision(model);
        return v.empty() ? std::string() : v;
    }
    if (!set.empty() && sys::exists(modelPath(set))) return set;
    const std::string name = sys::lower(sys::fileName(model));
    const std::string prefix = model.substr(0, model.size() - sys::fileName(model).size());   // folder as written, with the slash
    std::vector<std::string> all;
    sys::listFiles(modelPath(prefix.empty() ? std::string(".") : prefix.substr(0, prefix.size() - 1)), all, 0);
    // a model of the download list takes the file that came with it
    for (auto& p : catalog())
        if (p.files.size() == 2 && sys::lower(p.files[0].name) == name)
            for (auto& f : all) if (sys::lower(f) == sys::lower(p.files[1].name)) return prefix + f;
    // else the one whose name fits the longest part of the model's name
    std::string found;
    size_t fits = 0;
    for (auto& f : all) {
        const std::string n = sys::lower(f);
        if (n.rfind("mmproj-", 0) != 0) continue;
        std::string base = n.substr(7);
        const size_t k = base.find_last_of('-');                      // drop "-Q8_0.gguf"
        if (k != std::string::npos) base = base.substr(0, k);
        if (base.size() > fits && name.rfind(base, 0) == 0) { fits = base.size(); found = prefix + f; }
    }
    return found;
}

std::vector<Device> Engine::devices(bool refresh) {
    std::lock_guard<std::mutex> g(devM_);
    std::string stamp = std::to_string(sys::fileSize(serverExe())) + ":" +
                        std::to_string(sys::fileSize(sys::join(sys::runtimeDir(), "ggml-cuda.dll")));
    if (devicesKnown_ && !refresh && stamp == devicesStamp_) return devices_;
    devices_.clear();
    if (!sys::exists(serverExe())) return devices_;
    std::string out; unsigned long code = 1;
    if (sys::runCapture(serverExe(), "--list-devices", sys::runtimeDir(), out, code, 60000) && code == 0) {
        size_t p = 0;
        while (p < out.size()) {
            size_t e = out.find('\n', p);
            if (e == std::string::npos) e = out.size();
            std::string line = sys::trim(out.substr(p, e - p));
            p = e + 1;
            size_t colon = line.find(": "), open = line.rfind(" (");
            if (colon == std::string::npos || open == std::string::npos || open <= colon) continue;
            Device d; d.id = line.substr(0, colon); d.name = line.substr(colon + 2, open - colon - 2);
            if (sscanf(line.c_str() + open, " (%llu MiB, %llu MiB free", &d.totalMiB, &d.freeMiB) >= 1) devices_.push_back(d);
        }
        devicesKnown_ = true; devicesStamp_ = stamp;
    } else sys::log("list-devices failed (" + std::to_string(code) + "): " + out);
    return devices_;
}

// Context size from the memory that is free now, when the setting is 0.
int Engine::pickContext(const std::string& model, const std::string& vision, const std::string& backend, const Device* d) {
    const int fixed = Settings::get().num("context");
    const GgufInfo g = readGguf(modelPath(model));
    if (fixed > 0) return fixed;
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    double budget = (double)ms.ullAvailPhys;
    // a graphics card with its own memory adds to the budget; integrated graphics shares the system memory
    const bool ownMemory = backend != "cpu" && d && (double)d->totalMiB * 1048576.0 < 0.4 * (double)ms.ullTotalPhys;
    if (ownMemory) budget += (double)d->freeMiB * 1048576.0;
    budget -= (double)sys::fileSize(modelPath(model));
    if (!vision.empty()) budget -= (double)sys::fileSize(modelPath(vision)) * 2;
    budget -= 4.0e9;                                                     // Windows, other programs, work buffers
    double tokens = budget * 0.6 / (double)g.kvBytesPerToken();
    double cap = Settings::get().num("context_max");
    if (cap < 8192) cap = 8192;
    if (g.contextLength && cap > (double)g.contextLength) cap = (double)g.contextLength;
    // the cache should stay on the card: letting it take more than a tenth pushes the model layers out and halves the speed
    if (ownMemory) cap = std::min(cap, std::max(16384.0, (double)d->freeMiB * 1048576.0 * 0.10 / (double)g.kvBytesPerToken()));
    if (tokens > cap) tokens = cap;
    if (tokens < 8192) tokens = std::min(8192.0, cap);
    return ((int)tokens / 4096) * 4096;
}

// Mixture-of-experts models that do not fit on the card: llama.cpp's own fitting leaves the expert weights in system
// memory and copies them to the card for every step, which is slow. Faster (measured 2.5x for Inkling-2 on a 12 GB
// card): keep as many whole layers of experts on the card as fit - the layers a looped model runs three times first -
// and let the processor compute the rest itself.
std::string Engine::expertPlacement(const std::string& model, const Device& d, int context) {
    const GgufInfo g = readGguf(modelPath(model));
    if (g.expertBytes.empty()) return "";
    double experts = 0;
    for (auto& kv : g.expertBytes) experts += (double)kv.second;
    const double dense = (double)sys::fileSize(modelPath(model)) - experts;
    const double cache = (double)context * (double)g.kvBytesPerToken() + 3.0e8;
    const double budget = (double)d.freeMiB * 1048576.0 - dense - cache - 9.0e8 /* work buffers */ - 6.0e8 /* margin */;
    if (budget >= experts || budget <= 0) return "";          // everything fits, or not even the rest does

    std::vector<int> order;
    if (g.arch == "inkling2_loop") for (auto& kv : g.expertBytes) if (kv.first >= 6 && kv.first <= 17) order.push_back(kv.first);
    for (auto& kv : g.expertBytes) if (std::find(order.begin(), order.end(), kv.first) == order.end()) order.push_back(kv.first);
    double used = 0;
    std::string cpu;
    int onCard = 0;
    for (int layer : order) {
        const double size = (double)g.expertBytes.at(layer);
        if (used + size <= budget) { used += size; onCard++; }
        else cpu += (cpu.empty() ? "" : "|") + std::to_string(layer);
    }
    sys::log("experts of " + std::to_string(onCard) + " of " + std::to_string(g.expertBytes.size()) + " layers on " + d.id);
    return " --no-op-offload -ngl 999 --fit off -ot \"blk\\.(" + cpu + ")\\..*_exps.*=CPU\"";
}

bool Engine::launch(const std::string& model, const Plan& p, std::string& err) {
    const std::string vision = visionFor(model);
    port_ = freePort();
    key_ = sys::randomHex(24);
    int parallel = std::max(1, std::min(8, Settings::get().num("parallel")));
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    std::string args = "-m \"" + modelPath(model) + "\"";
    if (!vision.empty()) args += " --mmproj \"" + modelPath(vision) + "\"";
    args += " --host 127.0.0.1 --port " + std::to_string(port_);
    args += " --no-ui --jinja --offline -np " + std::to_string(parallel) + " --kv-unified -c " + std::to_string(p.context);
    args += " --cache-ram " + std::string(ms.ullTotalPhys > 48000000000ull ? "8192" : "2048");
    if (p.backend == "cpu") args += " --device none -ngl 0 --no-mmproj-offload";

    else {
        args += " --device " + p.device;
        args += p.placement;
        // on a small card the picture encoder would push model layers out of video memory: keep it on the processor
        for (auto& d : devices()) if (d.id == p.device && d.totalMiB < 20000) args += " --no-mmproj-offload";
    }
    if (Settings::get().num("threads") > 0) args += " -t " + std::to_string(Settings::get().num("threads"));
    std::string adapters;                                   // relative paths: a drive colon would split the list
    for (auto& l : loras::active(true)) {
        std::string f = l.file;
        for (auto& c : f) if (c == '/') c = '\\';
        char w[32]; snprintf(w, sizeof w, "%.2f", l.weight);
        adapters += (adapters.empty() ? "" : ",") + std::string("..\\..\\MODEL\\LORAs\\") + f + ":" + w;
    }
    if (!adapters.empty()) args += " --lora-scaled \"" + adapters + "\"";
    args += " --log-colors off";
    args += " --log-file \"" + engineLog() + "\"";
    sys::makeDirs(sys::join(sys::dataDir(), "logs"));
    sys::removeFile(engineLog());
    sys::log("engine: " + args);

    std::wstring cmd = sys::widen("\"" + serverExe() + "\" " + args), cwd = sys::widen(sys::runtimeDir());
    STARTUPINFOW si = {}; si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    SetEnvironmentVariableW(L"LLAMA_API_KEY", sys::widen(key_).c_str());     // not visible on the command line
    BOOL ok = CreateProcessW(sys::widen(serverExe()).c_str(), &cmd[0], nullptr, nullptr, FALSE,
                             CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, cwd.c_str(), &si, &pi);
    DWORD le = GetLastError();
    SetEnvironmentVariableW(L"LLAMA_API_KEY", nullptr);
    if (!ok) { err = "cannot start the engine (error " + std::to_string(le) + ")"; return false; }
    if (!job_) {                                     // the engine ends together with this app, however it ends
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &li, sizeof li);
    }
    AssignProcessToJobObject(job_, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    { std::lock_guard<std::mutex> g(m_); process_ = pi.hProcess;
      info_.context = p.context; info_.parallel = parallel; info_.backend = p.backend; info_.device = p.device; info_.vision = !vision.empty(); }

    for (;;) {
        if (abort_) { err = "stopped"; killProcess(); return false; }
        DWORD code = 0;
        if (WaitForSingleObject(pi.hProcess, 250) == WAIT_OBJECT_0) {
            GetExitCodeProcess(pi.hProcess, &code);
            std::string why = logProblem();
            if (code == 0xC0000135) why = "a DLL is missing: install the Microsoft Visual C++ runtime";
            char hex[32]; snprintf(hex, sizeof hex, "0x%08lX", code);
            err = "the engine stopped while loading (" + std::string(hex) + ")" + (why.empty() ? "" : ": " + why);
            killProcess(); return false;
        }
        SOCKET s = connectLocal(port_);
        if (s == INVALID_SOCKET) continue;
        DWORD to = 2000; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);
        char buf[64] = {};
        bool healthy = sendAll(s, "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n") &&
                       recv(s, buf, sizeof buf - 1, 0) >= 12 && strncmp(buf + 9, "200", 3) == 0;
        closesocket(s);
        if (healthy) return true;
    }
}

void Engine::loader(std::string model) {
    const double t0 = sys::now();
    std::string want = sys::lower(Settings::get().str("backend")), err;
    if (isStrata(model)) {
        const bool ready = launchStrata(model, err);
        if (!ready) sys::log("strata failed: " + err);
        std::lock_guard<std::mutex> g(m_);
        info_.phase = ready ? "ready" : (abort_ ? "stopped" : "failed");
        info_.error = ready || abort_ ? "" : err;
        info_.loadSeconds = sys::now() - t0;
        return;
    }
    std::vector<Device> dev = devices(true);
    std::vector<std::string> order;
    if (want == "cuda" || want == "vulkan" || want == "cpu") order = {want};
    else order = {"cuda", "vulkan", "cpu"};
    const std::string vision = visionFor(model);
    bool ok = false;
    for (auto& backend : order) {
        const Device* d = nullptr;
        if (backend != "cpu") {
            const std::string prefix = backend == "cuda" ? "CUDA" : "Vulkan";
            for (auto& x : dev) if (x.id.rfind(prefix, 0) == 0 && (!d || x.freeMiB > d->freeMiB)) d = &x;
            if (!d) {
                if (order.size() == 1) err = backend == "cuda" ? "no CUDA device: install the CUDA libraries (NVIDIA only)" : "no Vulkan graphics device was found";
                continue;
            }
        }
        Plan p; p.backend = backend; p.device = d ? d->id : ""; p.context = pickContext(model, vision, backend, d);
        if (d) p.placement = expertPlacement(model, *d, p.context);
        if (launch(model, p, err)) { ok = true; break; }
        if (!p.placement.empty() && !abort_) {             // let the engine decide by itself instead
            sys::log("expert placement failed: " + err);
            p.placement.clear();
            if (launch(model, p, err)) { ok = true; break; }
        }
        sys::log("backend " + backend + " failed: " + err);
        if (abort_) break;
    }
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
    const std::string path = modelPath(model);
    if (!sys::exists(path) || sys::isDir(path)) return finish(false, "There is no such file.");
    GgufInfo g = readGguf(path);
    if (isStrata(model)) { g = GgufInfo(); g.ok = true; g.arch = "STRATA pack"; }
    if (!g.ok) return finish(false, "This is not a .gguf model file (the engine reads GGUF only).");
    if (g.arch == "clip" || g.arch == "mmproj") return finish(false, "This is a vision file, not a language model. Put it in the Vision file field.");
    if (!vision.empty() && !readGguf(modelPath(vision)).ok) return finish(false, "The vision file cannot be read as GGUF.");
    const unsigned long long bytes = sys::fileSize(path);
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    const std::string about = (g.name.empty() ? sys::fileName(path) : g.name) + " (" + g.arch + ", " + sys::humanSize(bytes) + ")";
    if (!isStrata(model) && !installed()) return finish(false, about + ": the engine is not installed yet. Download it below first.");
    stage("loading " + about);
    halt();
    startModel(model);
    for (;;) {
        const EngineInfo i = info();
        if (i.phase == "ready") break;
        if (testCancel_) return finish(false, "");
        if (i.phase != "starting") {
            std::string why = i.error.empty() ? "the engine did not start" : i.error;
            if (bytes > ms.ullTotalPhys) why += ". The file is larger than the memory of this PC (" + sys::humanSize(ms.ullTotalPhys) + ")";
            return finish(false, about + ": " + why + ".");
        }
        Sleep(200);
    }
    const EngineInfo i = info();
    stage("asking a short question");
    Json msgs = Json::array(), u = Json::object();
    u["role"] = "user"; u["content"] = "Reply with the single word OK."; msgs.push(u);
    std::string answer;
    const Reply r = chatNow(msgs, Json::array(), "none", 400, testCancel_, [&](const Delta& d) { answer += d.text + d.reasoning; });
    if (!r.ok) return finish(false, about + " loads, but cannot answer: " + r.error);
    if (sys::trim(answer).empty()) return finish(false, about + " loads, but its answer is empty (no chat template?).");
    const char* where = i.backend == "cpu" ? "the processor" : i.backend == "cuda" ? "CUDA" : "Vulkan";
    char b[200];
    snprintf(b, sizeof b, " loads on %s in %.0f s, context %d K, %.1f tokens per second, pictures: %s.",
             where, i.loadSeconds, i.context / 1024, r.tokensPerSecond, i.vision ? "yes" : "no");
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
        if (!isStrata(model) && !sys::exists(serverExe())) { info_.phase = "failed"; info_.error = "the engine is not installed yet: open Settings and download it"; return; }
        if (model.empty()) { info_.phase = "failed"; info_.error = "there is no model yet: open Settings and download one"; return; }
        info_.phase = "starting"; info_.model = model;
    }
    if (th_.joinable()) th_.join();
    abort_ = false;
    th_ = std::thread([this, model] { loader(model); });
}

void Engine::killProcess() {
    std::lock_guard<std::mutex> g(m_);
    if (!process_) return;
    TerminateProcess(process_, 0);
    WaitForSingleObject(process_, 10000);
    CloseHandle(process_); process_ = nullptr;
}

void Engine::stop() {
    if (testing_) testCancel_ = true;
    halt();
}

void Engine::halt() {
    std::lock_guard<std::mutex> s(startStop_);
    abort_ = true;
    if (th_.joinable()) th_.join();
    killProcess();
    strataOn_ = false;
    strata_.stop();
    std::lock_guard<std::mutex> g(m_);
    info_ = EngineInfo();
}

EngineInfo Engine::info() {
    std::lock_guard<std::mutex> g(m_);
    if (info_.phase == "ready" && strataOn_ && !strata_.alive()) {
        info_.phase = "failed"; info_.error = "the STRATA engine stopped unexpectedly (see DATA\\logs\\strata.log)"; strataOn_ = false;
    }
    if (info_.phase == "ready" && process_ && WaitForSingleObject(process_, 0) == WAIT_OBJECT_0) {
        std::string why = logProblem();
        info_.phase = "failed"; info_.error = "the engine stopped unexpectedly" + (why.empty() ? std::string() : ": " + why);
        CloseHandle(process_); process_ = nullptr;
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

Reply Engine::chatNow(const Json& messages, const Json& tools, const std::string& reasoning, int maxTokens, const std::atomic<bool>& cancel,
                   const std::function<void(const Delta&)>& onDelta) {
    if (strataOn_) return chatStrata(messages, tools, reasoning, maxTokens, cancel, onDelta);
    Reply r;
    int port; std::string key;
    { std::lock_guard<std::mutex> g(m_); port = port_; key = key_; }
    Json body = Json::object();
    body["messages"] = messages;
    if (!tools.a.empty()) body["tools"] = tools;
    body["stream"] = true;
    if (maxTokens > 0) body["max_tokens"] = maxTokens;
    body["return_progress"] = true;
    body["timings_per_token"] = true;
    Json so = Json::object(); so["include_usage"] = true; body["stream_options"] = so;
    if (!reasoning.empty()) { Json k = Json::object(); k["reasoning_effort"] = reasoning; body["chat_template_kwargs"] = k; }
    const std::string payload = body.dump();

    SOCKET s = connectLocal(port);
    if (s == INVALID_SOCKET) { r.error = "cannot reach the engine"; return r; }
    std::string head = "POST /v1/chat/completions HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer " + key +
                       "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " + std::to_string(payload.size()) + "\r\n\r\n";
    if (!sendAll(s, head) || !sendAll(s, payload)) { closesocket(s); r.error = "cannot send to the engine"; return r; }

    std::string raw, data;         // raw: bytes from the socket; data: the body with chunk framing removed
    bool headers = false, chunked = false, done = false;
    int status = 0;
    size_t chunkLeft = 0;
    char buf[8192];
    while (!done) {
        if (cancel) { r.cancelled = true; break; }          // closing the socket stops the generation
        fd_set set; FD_ZERO(&set); FD_SET(s, &set);
        timeval tv = {0, 200000};
        int sel = select(0, &set, nullptr, nullptr, &tv);
        if (sel == 0) continue;
        int n = sel > 0 ? recv(s, buf, sizeof buf, 0) : -1;
        if (n <= 0) break;
        raw.append(buf, n);
        if (!headers) {
            size_t e = raw.find("\r\n\r\n");
            if (e == std::string::npos) continue;
            std::string h = sys::lower(raw.substr(0, e));
            status = atoi(h.c_str() + 9);
            chunked = h.find("transfer-encoding: chunked") != std::string::npos;
            raw.erase(0, e + 4); headers = true;
        }
        if (chunked) {
            for (;;) {
                if (chunkLeft) {
                    size_t take = std::min(chunkLeft, raw.size());
                    data.append(raw, 0, take); raw.erase(0, take); chunkLeft -= take;
                    if (chunkLeft) break;
                }
                while (raw.compare(0, 2, "\r\n") == 0) raw.erase(0, 2);
                size_t e = raw.find("\r\n");
                if (e == std::string::npos) break;
                chunkLeft = (size_t)strtoull(raw.c_str(), nullptr, 16);
                raw.erase(0, e + 2);
                if (!chunkLeft) { done = true; break; }
            }
        } else { data += raw; raw.clear(); }
        if (status != 200) continue;
        size_t nl;
        while ((nl = data.find('\n')) != std::string::npos) {
            std::string line = data.substr(0, nl);
            data.erase(0, nl + 1);
            if (line.rfind("data: ", 0) != 0) continue;
            line = sys::trim(line.substr(6));
            if (line == "[DONE]") { r.ok = true; done = true; break; }
            bool good; Json j = Json::parse(line, &good);
            if (!good) continue;
            if (j.has("error")) { r.error = j.get("error").str("message", "engine error"); done = true; break; }
            Delta d;
            const Json& pr = j.get("prompt_progress");
            if (!pr.isNull()) { d.promptDone = pr.integer("processed", 0); d.promptTotal = pr.integer("total", 0); }
            const Json& ch = j.get("choices");
            if (!ch.a.empty()) {
                const Json& dl = ch.a[0].get("delta");
                d.text = dl.str("content"); d.reasoning = dl.str("reasoning_content");
                for (auto& tc : dl.get("tool_calls").a) {              // arrives in pieces
                    const size_t i = (size_t)std::max(0, tc.integer("index", 0));
                    if (i > 32) continue;
                    if (r.calls.size() <= i) r.calls.resize(i + 1);
                    if (!tc.str("id").empty()) r.calls[i].id = tc.str("id");
                    r.calls[i].name += tc.get("function").str("name");
                    r.calls[i].args += tc.get("function").str("arguments");
                    d.tool = true;
                }
                std::string f = ch.a[0].str("finish_reason");
                if (!f.empty()) r.finish = f;
            }
            const Json& t = j.get("timings");
            if (!t.isNull()) { r.tokensPerSecond = t.num("predicted_per_second", r.tokensPerSecond); r.tokens = t.integer("predicted_n", r.tokens); }
            const Json& u = j.get("usage");
            if (!u.isNull()) { r.promptTokens = u.integer("prompt_tokens", 0); r.tokens = u.integer("completion_tokens", r.tokens); }
            onDelta(d);
        }
    }
    closesocket(s);
    if (!r.ok && !r.cancelled && r.error.empty()) {
        if (headers && status != 200) {
            bool good; Json j = Json::parse(data, &good);
            r.error = good ? j.get("error").str("message", "engine error " + std::to_string(status)) : "engine error " + std::to_string(status);
        } else if (!r.finish.empty()) r.ok = true;
        else r.error = "the connection to the engine was lost";
    }
    return r;
}

Engine::Loan::~Loan() { if (engine) engine->lent_ = false; }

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
    halt();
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
        DWORD pid = 0;
        { std::lock_guard<std::mutex> g(m_); pid = strataOn_ ? strata_.pid() : process_ ? GetProcessId(process_) : 0; }
        GpuWatch watch;
        if (pid && i.backend != "cpu") watch.start(pid);
        r = chatNow(messages, tools, reasoning, maxTokens, cancel, onDelta);
        watch.stop();
        if (pid && i.backend != "cpu") {
            const double peak = watch.peakUse();
            char b[200];
            snprintf(b, sizeof b, "answer on %s (%s): %d tokens, %.1f per second", i.backend.c_str(), i.device.c_str(), r.tokens, r.tokensPerSecond);
            std::string line = sys::timestamp() + " " + b + "\r\n" + watch.summary();
            if (peak >= 0 && peak < 15 && r.tokens > 40) line += "WARNING: " + i.backend + " was chosen but the graphics adapter stayed idle.\r\n";
            const std::string file = sys::join(sys::dataDir(), "logs\\gpu.log");
            if (sys::fileSize(file) > 2000000) sys::removeFile(file);
            if (sys::fileSize(file) == 0) line = "graphics adapters:\r\n" + gpumon::adapters() + "\r\n" + line;
            if (FILE* f = _wfopen(sys::widen(file).c_str(), L"ab")) { fwrite(line.data(), 1, line.size(), f); fclose(f); }
        }
    }
    release();
    return r;
}
