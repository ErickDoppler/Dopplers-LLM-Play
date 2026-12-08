// Dopplers LLM Play: starts the web server and shows it in a window (or serves only, with --serve).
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
#include <cstdio>
#include <thread>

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
    HANDLE once = CreateMutexW(nullptr, TRUE, (L"Local\\DopplersLLMPlay-" + std::to_wstring(h)).c_str());
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) {
        // the running copy comes up, even from the tray
        if (FindWindowW(L"DopplersLLMPlay", nullptr)) { if (!hidden) showRunningWindow(); }
        else if (!serve) MessageBoxW(nullptr, L"Dopplers LLM Play is already running.", L"Dopplers LLM Play", MB_ICONINFORMATION);
        return 1;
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
            return s;
        };
        // loading and unloading may take a while: the window must stay responsive
        hooks.model = [](bool load) { std::thread([load] { if (load) Engine::get().start(); else Engine::get().stop(); }).detach(); };
        hooks.trayOnClose = [&st] { return st.str("tray") != "off"; };
        hooks.setTrayOnClose = [&st](bool on) { st.set("tray", on ? "on" : "off"); };
        hooks.firstHide = [&st] { if (st.str("tray_told") == "yes") return false; st.set("tray_told", "yes"); return true; };
        hooks.outputFolder = sys::outputDir();
        rc = runWindow(WebServer::get().url(), WebServer::get().origin(), hooks, hidden);
    }

    WebServer::get().stop();
    Chats::get().shutdown();
    Downloader::get().cancel();
    images::stopTest();
    media::shutdown();
    Engine::get().stop();
    return rc;
}
