#include "core/strata.h"
#include "util/sys.h"
#include <cstdio>
#include <cstring>

namespace strata {
namespace {
// one argument of a command line, quoted the way CommandLineToArgvW reads it
std::string quoted(const std::string& s) {
    if (!s.empty() && s.find_first_of(" \t\"") == std::string::npos) return s;
    std::string o = "\"";
    size_t slashes = 0;
    for (char c : s) {
        if (c == '\\') { slashes++; continue; }
        if (c == '"') { o.append(slashes * 2 + 1, '\\'); o += '"'; }
        else { o.append(slashes, '\\'); o += c; }
        slashes = 0;
    }
    o.append(slashes * 2, '\\');
    return o + "\"";
}
// a picture path as the protocol writes it
std::string escaped(const std::string& path) {
    std::string o;
    for (char c : path) {
        if (c == ' ') o += "%20"; else if (c == '%') o += "%25"; else o += c;
    }
    return o;
}
}

bool Process::start(const std::string& exe, const std::vector<std::string>& args, const std::string& log, HANDLE job,
                    const std::atomic<bool>& abort, std::string& err) {
    stop();
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE childIn = nullptr, childOut = nullptr;
    if (!CreatePipe(&childIn, &in_, &sa, 1 << 20) || !CreatePipe(&out_, &childOut, &sa, 1 << 20)) { err = "cannot make the pipes"; return false; }
    SetHandleInformation(in_, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_, HANDLE_FLAG_INHERIT, 0);
    HANDLE logFile = CreateFileW(sys::widen(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::string cmd = quoted(exe);
    for (auto& a : args) cmd += " " + quoted(a);
    std::wstring w = sys::widen(cmd), dir = sys::widen(exe.substr(0, exe.find_last_of("\\/")));
    STARTUPINFOW si = {}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = childIn; si.hStdOutput = childOut; si.hStdError = logFile != INVALID_HANDLE_VALUE ? logFile : childOut;
    PROCESS_INFORMATION pi = {};
    const BOOL ok = sys::startProcess(sys::widen(exe).c_str(), &w[0], CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, dir.c_str(), &si, &pi);
    const DWORD le = GetLastError();
    CloseHandle(childIn); CloseHandle(childOut);
    if (logFile != INVALID_HANDLE_VALUE) CloseHandle(logFile);
    if (!ok) { err = "cannot start the STRATA engine (error " + std::to_string(le) + ")"; stop(); return false; }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    process_ = pi.hProcess;
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    { std::lock_guard<std::mutex> g(m_); lines_.clear(); eof_ = false; }
    context_ = 0; info_.clear();
    reader_ = std::thread([this] { read(); });
    std::string l;
    for (;;) {
        // a loading engine does not read its input: ending it at once spares the wait for an answer to QUIT
        if (abort) { err = "stopped"; TerminateProcess(process_, 0); stop(); return false; }
        if (!line(l, 200)) {
            std::unique_lock<std::mutex> g(m_);
            if (!eof_) continue;
            g.unlock();
            std::string text;
            sys::readFile(log, text);
            const size_t k = text.rfind("error");
            err = "the STRATA engine stopped while loading";
            if (k != std::string::npos) { const size_t a = text.rfind('\n', k), b = text.find('\n', k); err += ": " + sys::trim(text.substr(a == std::string::npos ? 0 : a, b - (a == std::string::npos ? 0 : a))).substr(0, 300); }
            stop();
            return false;
        }
        if (l.rfind("INFO ", 0) == 0) info_ = l.substr(5);
        else if (l.rfind("READY", 0) == 0) { context_ = atoi(l.c_str() + 5); return true; }
        else if (l.rfind("ERR", 0) == 0) { err = "STRATA: " + sys::trim(l.substr(3)); stop(); return false; }
    }
}

void Process::read() {
    std::string pending;
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(out_, buf, sizeof buf, &n, nullptr) && n) {
        pending.append(buf, n);
        size_t e;
        while ((e = pending.find('\n')) != std::string::npos) {
            std::string l = pending.substr(0, e);
            pending.erase(0, e + 1);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            std::lock_guard<std::mutex> g(m_);
            lines_.push_back(std::move(l));
            cv_.notify_all();
        }
    }
    std::lock_guard<std::mutex> g(m_);
    eof_ = true;
    cv_.notify_all();
}

bool Process::line(std::string& out, int waitMs) {
    std::unique_lock<std::mutex> g(m_);
    cv_.wait_for(g, std::chrono::milliseconds(waitMs), [&] { return !lines_.empty() || eof_; });
    if (lines_.empty()) return false;
    out = std::move(lines_.front());
    lines_.pop_front();
    return true;
}

bool Process::send(const std::string& text) {
    const std::string l = text + "\n";
    size_t off = 0;
    while (off < l.size()) {
        DWORD n = 0;
        if (!in_ || !WriteFile(in_, l.data() + off, (DWORD)(l.size() - off), &n, nullptr) || !n) return false;
        off += n;
    }
    return true;
}

bool Process::alive() const { return process_ && WaitForSingleObject(process_, 0) == WAIT_TIMEOUT; }
DWORD Process::pid() const { return process_ ? GetProcessId(process_) : 0; }

void Process::stop() {
    if (process_) {
        send("QUIT");
        if (in_) { CloseHandle(in_); in_ = nullptr; }
        if (WaitForSingleObject(process_, 8000) != WAIT_OBJECT_0) { TerminateProcess(process_, 0); WaitForSingleObject(process_, 10000); }
        CloseHandle(process_); process_ = nullptr;
    }
    if (in_) { CloseHandle(in_); in_ = nullptr; }
    if (reader_.joinable()) reader_.join();
    if (out_) { CloseHandle(out_); out_ = nullptr; }
}

Stats Process::generate(const std::vector<int>& ids, const std::vector<std::string>& images, int maxNew, const Sampling& s,
                        const std::atomic<bool>& cancel, const std::function<void(int)>& token,
                        const std::function<void(int, int)>& progress, int slot) {
    Stats st;
    if (!alive()) { st.error = "the STRATA engine is not running"; return st; }
    char head[256];
    const std::string command = slot ? "BGEN " + std::to_string(slot) : std::string("GEN");
    snprintf(head, sizeof head, "%s %d temperature=%.3f top_p=%.3f top_k=%d min_p=%.3f penalty_present=%.3f", command.c_str(), maxNew, s.temperature, s.topP, s.topK, s.minP, s.presence);
    std::string req = head;
    for (auto& i : images) req += " image=" + escaped(i);
    req += " ";
    for (size_t i = 0; i < ids.size(); i++) { if (i) req += ','; req += std::to_string(ids[i]); }
    if (!send(req)) { st.error = "cannot send to the STRATA engine"; return st; }
    bool stopping = false;
    std::string l;
    for (;;) {
        if (cancel && !stopping) { send(slot ? "BSTOP " + std::to_string(slot) : std::string("STOP")); stopping = true; }
        if (!line(l, 100)) {
            std::lock_guard<std::mutex> g(m_);
            if (eof_ && lines_.empty()) { st.error = "the STRATA engine stopped unexpectedly"; return st; }
            continue;
        }
        if (l.rfind("T ", 0) == 0) token(atoi(l.c_str() + 2));
        else if (l.rfind("PP ", 0) == 0) {
            int done = 0, total = 0;
            if (sscanf(l.c_str() + 3, "%d %d", &done, &total) == 2) progress(done, total);
        } else if (l.rfind("DONE ", 0) == 0) {
            // DONE made prompt prompt_ms decode_ms finish accepted offered reused 0 0
            char finish[32] = "";
            sscanf(l.c_str() + 5, "%d %d %lf %lf %31s %d %d %d", &st.generated, &st.prompt, &st.promptMs, &st.decodeMs, finish,
                   &st.draftsTaken, &st.draftsOffered, &st.reused);
            st.finish = finish;
            if (slot) continue;              // the prompt is read: BADM says whether the slot goes on writing
            st.ok = st.finish != "nonfinite";
            if (!st.ok) st.error = "the engine produced invalid numbers";
            return st;
        } else if (slot && l.rfind("BT ", 0) == 0) {
            int k = 0, id = 0;
            if (sscanf(l.c_str() + 3, "%d %d", &k, &id) == 2 && k == slot) token(id);
        } else if (slot && (l.rfind("BADM ", 0) == 0 || l.rfind("BDONE ", 0) == 0)) {
            const bool done = l[1] == 'D';
            int k = 0, a = 0;
            char finish[32] = "";
            double ms = 0;
            const int got = done ? sscanf(l.c_str() + 6, "%d %d %31s %lf", &k, &a, finish, &ms) : sscanf(l.c_str() + 5, "%d %d", &k, &a);
            if (got < 2 || k != slot || (!done && a)) continue;          // bound to the slot: tokens follow
            if (done) { st.generated = a; st.finish = finish; st.decodeMs = ms; }
            st.ok = st.finish != "nonfinite";
            if (!st.ok) st.error = "the engine produced invalid numbers";
            return st;
        } else if (l.rfind("ERR", 0) == 0) {
            st.error = "STRATA: " + sys::trim(l.substr(3));
            // a refused request leaves the engine up; a failed step ends it
            return st;
        }
    }
}

}  // namespace strata
