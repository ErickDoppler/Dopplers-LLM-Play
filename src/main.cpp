// Dopplers LLM Play: starts the web server and shows it in a window (or serves only, with --serve).
#include "core/schedule.h"
#include "core/chats.h"
#include "core/download.h"
#include "core/engine.h"
#include "core/images.h"
#include "core/media.h"
#include "core/settings.h"
#include "ui/window.h"
#include "util/sys.h"
#include "web/server.h"
#include <shellapi.h>
#include <atomic>
#include <cstdio>
#include <thread>

namespace {
// Exit takes as long as unloading the model, with no window left to show it. A named mark tells a copy started
// meanwhile to wait, and a time limit makes sure that this one ends: its engines end with it.
const DWORD kExitLimitMs = 40000;
std::wstring g_closingName;
std::atomic<const char*> g_exitStep{"closing the window"};

void beginClosing() {
    static std::atomic<bool> begun{false};
    if (begun.exchange(true)) return;
    CreateMutexW(nullptr, FALSE, g_closingName.c_str());        // held open until the process is gone
    sys::log("exit: started");
    std::thread([] {
        Sleep(kExitLimitMs);
        sys::log(std::string("exit: stuck while ") + g_exitStep.load() + ", ending the process");
        TerminateProcess(GetCurrentProcess(), 1);
    }).detach();
}
void exitStep(const char* what) { g_exitStep = what; sys::log(std::string("exit: ") + what); }

bool closingMark() {
    HANDLE mark = OpenMutexW(SYNCHRONIZE, FALSE, g_closingName.c_str());
    if (mark) CloseHandle(mark);
    return mark != nullptr;
}
bool got(HANDLE once, DWORD ms) {
    const DWORD w = WaitForSingleObject(once, ms);
    return w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
}
// A copy that was just closed may still be unloading: true when it has gone and this one may start.
bool waitForClosingCopy(HANDLE once) {
    for (DWORD waited = 0; waited < kExitLimitMs + 20000 && closingMark(); waited += 500)
        if (got(once, 500)) return true;
    return got(once, 500);                                       // it may have gone just now
}
}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    bool serve = false, hidden = false;
    int port = 0;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; i++) {
        const std::string a = sys::narrow(argv[i]);
        if (a == "--serve") serve = true;
        else if (a == "--tray") hidden = true;          // start in the tray, without a window
        else if (a == "--port" && i + 1 < argc) port = atoi(sys::narrow(argv[++i]).c_str());
    }
    LocalFree(argv);
    SetProcessDPIAware();

    // one instance per folder: they would share the chat files
    const std::string folder = sys::lower(sys::exeDir());
    unsigned long long h = 1469598103934665603ull;
    for (unsigned char c : folder) h = (h ^ c) * 1099511628211ull;
    const std::wstring name = L"Local\\DopplersLLMPlay-" + std::to_wstring(h);
    g_closingName = name + L"-closing";
    HANDLE once = CreateMutexW(nullptr, TRUE, name.c_str());
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) {
        const bool closing = closingMark();
        if (!waitForClosingCopy(once)) {
            // the running copy comes up, even from the tray
            if (FindWindowW(L"DopplersLLMPlay", nullptr)) { if (!hidden) showRunningWindow(); }
            else if (!serve) MessageBoxW(nullptr, closing ? L"Dopplers LLM Play is still closing. Try again in a moment."
                                                          : L"Dopplers LLM Play is already running.", L"Dopplers LLM Play", MB_ICONINFORMATION);
            return 1;
        }
    }

    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    for (const std::string& d : {sys::dataDir(), sys::modelDir(), sys::outputDir(), sys::modelDir() + "\\SD", sys::modelDir() + "\\LORAs"}) sys::makeDirs(d);
    if (!sys::isDir(sys::dataDir())) {
        MessageBoxW(nullptr, L"The app folder is not writable. Move Dopplers LLM Play to a folder you can write to.", L"Dopplers LLM Play", MB_ICONERROR);
        return 1;
    }
    // The picture engine needs Microsoft's Visual C++ runtime. A copy comes with the app in DATA\vc: Windows takes an
    // installed one first, and the programs the app starts find this one on their path when there is none.
    {
        std::wstring path(32767, L'\0');
        path.resize(GetEnvironmentVariableW(L"PATH", &path[0], (DWORD)path.size()));
        SetEnvironmentVariableW(L"PATH", (sys::widen(sys::join(sys::dataDir(), "vc")) + L";" + path).c_str());
    }
    std::string err;
    images::forgetStoppedBakery();
    Chats::get().start();
    if (port) Settings::get().set("local_port", std::to_string(port));
    if (!WebServer::get().start(err)) {
        MessageBoxW(nullptr, sys::widen("The web server cannot start: " + err).c_str(), L"Dopplers LLM Play", MB_ICONERROR);
        Chats::get().shutdown();
        return 1;
    }
    Engine::get().warmCache(Engine::get().chosenModel());
    int rc = 0;
    if (serve) {                    // no window: write the address for scripts and wait until the process is ended
        const std::string url = WebServer::get().url() + "\n";
        sys::writeFile(sys::join(sys::dataDir(), "logs\\url.txt"), url);
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD n;
        if (out && out != INVALID_HANDLE_VALUE) WriteFile(out, url.data(), (DWORD)url.size(), &n, nullptr);
        Sleep(INFINITE);
    } else {
        Settings& st = Settings::get();
        WindowHooks hooks;
        hooks.status = [&st] {
            AppStatus s;
            Chats::get().activity(s.running, s.asking, s.finished);
            const EngineInfo e = Engine::get().info();
            s.loaded = e.phase == "ready" || e.phase == "starting";
            s.failed = e.phase == "failed";
            s.model = sys::fileName(e.model);
            s.webUrl = WebServer::get().webAddress();
            schedule::latest(s.reports, s.report);
            return s;
        };
        // loading and unloading may take a while: the window must stay responsive
        hooks.model = [](bool load) { std::thread([load] { if (load) Engine::get().start(); else Engine::get().stop(); }).detach(); };
        hooks.trayOnClose = [&st] { return st.str("tray") != "off"; };
        hooks.setTrayOnClose = [&st](bool on) { st.set("tray", on ? "on" : "off"); };
        hooks.firstHide = [&st] { if (st.str("tray_told") == "yes") return false; st.set("tray_told", "yes"); return true; };
        hooks.outputFolder = sys::outputDir();
        hooks.closing = beginClosing;
        schedule::start();                            // needs the window: it waits for the browser panel
        rc = runWindow(WebServer::get().url(), WebServer::get().origin(), hooks, hidden);
    }

    beginClosing();
    exitStep("stopping the schedules");
    schedule::stop();
    exitStep("stopping the web server");
    WebServer::get().stop();
    Engine::get().closing();
    exitStep("stopping the answers");
    Chats::get().shutdown();
    exitStep("unloading the model");              // early: it holds most of the memory
    Engine::get().stop();    exitStep("stopping downloads and tests");
    Downloader::get().cancel();
    images::stopTest();
    media::shutdown();
    sys::log("exit: done");
    // not a plain return: that would run destructors while detached threads may still use what they destroy
    TerminateProcess(GetCurrentProcess(), (UINT)rc);
    return rc;
}
