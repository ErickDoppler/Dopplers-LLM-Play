#include "core/engine.h"
#include "core/gguf.h"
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
Engine::~Engine() { stop(); }

bool Engine::installed() { return sys::exists(serverExe()); }

std::vector<std::string> Engine::models() {
    std::vector<std::string> all, out;
    sys::listFiles(sys::modelDir(), all, 4);
    for (auto& f : all) {
        std::string l = sys::lower(f), n = sys::lower(sys::fileName(f));
        if (l.size() < 5 || l.compare(l.size() - 5, 5, ".gguf") != 0) continue;
        if (n.rfind("mmproj", 0) == 0 || n.rfind("imatrix", 0) == 0 || n.rfind("dspark", 0) == 0) continue;
        size_t k = n.find("-of-");                                   // split models: list the first part only
        if (k != std::string::npos && k >= 5 && n.compare(k - 5, 5, "00001") != 0) continue;
        out.push_back(f);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string Engine::chosenModel() {
    auto m = models();
    for (const std::string& want : {Settings::get().str("model"), std::string(kDefaultModel)})
        for (auto& f : m) if (!want.empty() && sys::lower(f) == sys::lower(want)) return f;
    return m.empty() ? "" : m[0];
}

std::string Engine::visionFor(const std::string& model) {
    std::string set = Settings::get().str("mmproj");
    if (!set.empty() && sys::exists(sys::join(sys::modelDir(), set))) return set;
    std::vector<std::string> all;
    sys::listFiles(sys::modelDir(), all, 4);
    const std::string name = sys::lower(sys::fileName(model));
    const std::string dir = model.substr(0, model.size() - sys::fileName(model).size());
    for (auto& f : all) {
        std::string n = sys::lower(sys::fileName(f));
        if (n.rfind("mmproj-", 0) != 0 || f.substr(0, f.size() - sys::fileName(f).size()) != dir) continue;
        std::string base = n.substr(7);
        size_t k = base.find_last_of('-');                           // drop "-Q8_0.gguf"
        if (k != std::string::npos) base = base.substr(0, k);
        if (!base.empty() && name.rfind(base, 0) == 0) return f;
    }
    return "";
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
    const GgufInfo g = readGguf(sys::join(sys::modelDir(), model));
    if (fixed > 0) return fixed;
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    double budget = (double)ms.ullAvailPhys;
    // a graphics card with its own memory adds to the budget; integrated graphics shares the system memory
    const bool ownMemory = backend != "cpu" && d && (double)d->totalMiB * 1048576.0 < 0.4 * (double)ms.ullTotalPhys;
    if (ownMemory) budget += (double)d->freeMiB * 1048576.0;
    budget -= (double)sys::fileSize(sys::join(sys::modelDir(), model));
    if (!vision.empty()) budget -= (double)sys::fileSize(sys::join(sys::modelDir(), vision)) * 2;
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

bool Engine::launch(const std::string& model, const Plan& p, std::string& err) {
    const std::string vision = visionFor(model);
    port_ = freePort();
    key_ = sys::randomHex(24);
    int parallel = std::max(1, std::min(8, Settings::get().num("parallel")));
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    std::string args = "-m \"" + sys::join(sys::modelDir(), model) + "\"";
    if (!vision.empty()) args += " --mmproj \"" + sys::join(sys::modelDir(), vision) + "\"";
    args += " --host 127.0.0.1 --port " + std::to_string(port_);
    args += " --no-ui --jinja --offline -np " + std::to_string(parallel) + " --kv-unified -c " + std::to_string(p.context);
    args += " --cache-ram " + std::string(ms.ullTotalPhys > 48000000000ull ? "8192" : "2048");
    if (p.backend == "cpu") args += " --device none -ngl 0 --no-mmproj-offload";
    else {
        args += " --device " + p.device;
        // on a small card the picture encoder would push model layers out of video memory: keep it on the processor
        for (auto& d : devices()) if (d.id == p.device && d.totalMiB < 20000) args += " --no-mmproj-offload";
    }
    if (Settings::get().num("threads") > 0) args += " -t " + std::to_string(Settings::get().num("threads"));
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
        if (launch(model, p, err)) { ok = true; break; }
        sys::log("backend " + backend + " failed: " + err);
        if (abort_) break;
    }
    std::lock_guard<std::mutex> g(m_);
    info_.phase = ok ? "ready" : (abort_ ? "stopped" : "failed");
    info_.error = ok || abort_ ? "" : err;
    info_.loadSeconds = sys::now() - t0;
}

void Engine::start() {
    std::lock_guard<std::mutex> s(startStop_);
    const std::string model = chosenModel();
    {
        std::lock_guard<std::mutex> g(m_);
        if (info_.phase == "starting" || info_.phase == "ready") return;
        info_ = EngineInfo();
        if (!sys::exists(serverExe())) { info_.phase = "failed"; info_.error = "the engine is not installed yet: open Setup and download it"; return; }
        if (model.empty()) { info_.phase = "failed"; info_.error = "there is no model yet: open Setup and download one"; return; }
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
    std::lock_guard<std::mutex> s(startStop_);
    abort_ = true;
    if (th_.joinable()) th_.join();
    killProcess();
    std::lock_guard<std::mutex> g(m_);
    info_ = EngineInfo();
}

EngineInfo Engine::info() {
    std::lock_guard<std::mutex> g(m_);
    if (info_.phase == "ready" && process_ && WaitForSingleObject(process_, 0) == WAIT_OBJECT_0) {
        std::string why = logProblem();
        info_.phase = "failed"; info_.error = "the engine stopped unexpectedly" + (why.empty() ? std::string() : ": " + why);
        CloseHandle(process_); process_ = nullptr;
    }
    return info_;
}

bool Engine::waitReady(const std::atomic<bool>& cancel, std::string& err) {
    EngineInfo i = info();
    if (i.phase == "ready") return true;
    start();
    for (;;) {
        i = info();
        if (i.phase == "ready") return true;
        if (i.phase != "starting") { err = i.error.empty() ? "the model was stopped" : i.error; return false; }
        if (cancel) { err = "cancelled"; return false; }
        Sleep(100);
    }
}

Reply Engine::chat(const Json& messages, const Json& tools, const std::string& reasoning, int maxTokens, const std::atomic<bool>& cancel,
                   const std::function<void(const Delta&)>& onDelta) {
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
