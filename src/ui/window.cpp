#include "ui/window.h"
#include "ui/browser.h"
#include "util/sys.h"
#include <shellapi.h>
#include <windowsx.h>
#include <objbase.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <thread>
#include "WebView2.h"

#ifndef NIN_SELECT
#define NIN_SELECT (WM_USER + 0)
#endif
#ifndef NIN_KEYSELECT
#define NIN_KEYSELECT (NIN_SELECT | 0x1)
#endif
#ifndef NIN_BALLOONUSERCLICK
#define NIN_BALLOONUSERCLICK (WM_USER + 5)
#endif
#ifndef NIF_SHOWTIP
#define NIF_SHOWTIP 0x00000080
#endif

namespace {
// interface ids from WebView2.h (MinGW has no __uuidof for them)
const IID kEnvDone = {0x4e8a3389, 0xc9d8, 0x4bd2, {0xb6, 0xb5, 0x12, 0x4f, 0xee, 0x6c, 0xc1, 0x4d}};
const IID kCtlDone = {0x6c4819f3, 0xc9b7, 0x4260, {0x81, 0x27, 0xc9, 0xf5, 0xbd, 0xe7, 0xf6, 0x8c}};
const IID kNavStart = {0x9adbe429, 0xf36d, 0x432b, {0x9d, 0xdc, 0xf8, 0x88, 0x1f, 0xbd, 0x76, 0xe3}};
const IID kNewWin = {0xd4c185fe, 0xc81c, 0x4989, {0x97, 0xaf, 0x2d, 0x3f, 0xa7, 0xab, 0x56, 0x51}};

const UINT WM_TRAY = WM_APP + 1;
enum Command { kOpen = 100, kWeb, kModel, kFolder, kToTray, kExit };

HWND g_wnd = nullptr;
ICoreWebView2Controller* g_ctl = nullptr;
ICoreWebView2* g_view = nullptr;
std::wstring g_url, g_origin;
WindowHooks g_hooks;
AppStatus g_status;
UINT g_showMessage = 0, g_taskbarMessage = 0;
int g_trayIcon = 0;                       // resource number shown now, 0 = no tray icon
bool g_maximised = false;

template <class I> class Handler : public I {
public:
    explicit Handler(const IID& iid) : iid_(iid) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, iid_)) { *out = static_cast<I*>(this); AddRef(); return S_OK; }
        *out = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override { LONG n = InterlockedDecrement(&refs_); if (!n) delete this; return n; }
    virtual ~Handler() {}
private:
    IID iid_; LONG refs_ = 1;
};

// web links leave the app and open in the default browser
void openOutside(const wchar_t* uri) {
    if (!uri) return;
    if (wcsncmp(uri, L"https://", 8) == 0 || wcsncmp(uri, L"http://", 7) == 0)
        ShellExecuteW(g_wnd, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
}
bool ours(const wchar_t* uri) {
    return uri && (wcsncmp(uri, (g_origin + L"/").c_str(), g_origin.size() + 1) == 0 || g_origin == uri);
}

struct NavStarting : Handler<ICoreWebView2NavigationStartingEventHandler> {
    NavStarting() : Handler(kNavStart) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a) override {
        LPWSTR uri = nullptr; a->get_Uri(&uri);
        if (!ours(uri)) { a->put_Cancel(TRUE); openOutside(uri); }
        CoTaskMemFree(uri); return S_OK;
    }
};
struct NewWindow : Handler<ICoreWebView2NewWindowRequestedEventHandler> {
    NewWindow() : Handler(kNewWin) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) override {
        LPWSTR uri = nullptr; a->get_Uri(&uri);
        a->put_Handled(TRUE);
        if (!ours(uri)) openOutside(uri);
        CoTaskMemFree(uri); return S_OK;
    }
};

// the chat's own page may use the microphone (voice input, started by its button)
struct Microphone : Handler<ICoreWebView2PermissionRequestedEventHandler> {
    Microphone() : Handler(IID_ICoreWebView2PermissionRequestedEventHandler) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* a) override {
        LPWSTR uri = nullptr; a->get_Uri(&uri);
        COREWEBVIEW2_PERMISSION_KIND kind = COREWEBVIEW2_PERMISSION_KIND_UNKNOWN_PERMISSION;
        a->get_PermissionKind(&kind);
        if (kind == COREWEBVIEW2_PERMISSION_KIND_MICROPHONE && ours(uri)) a->put_State(COREWEBVIEW2_PERMISSION_STATE_ALLOW);
        CoTaskMemFree(uri); return S_OK;
    }
};

void fit() { if (g_ctl) { RECT r; GetClientRect(g_wnd, &r); g_ctl->put_Bounds(r); } }

// ---------------------------------------------------------------- tray
NOTIFYICONDATAW trayData() {
    NOTIFYICONDATAW n = {};
    n.cbSize = sizeof n; n.hWnd = g_wnd; n.uID = 1;
    return n;
}
void copyTo(wchar_t* to, size_t room, const std::wstring& text) {
    wcsncpy(to, text.c_str(), room - 1); to[room - 1] = 0;
}
void trayUpdate(bool add) {
    const int icon = g_status.asking ? 3 : g_status.running ? 2 : g_status.failed ? 4 : 1;
    std::wstring tip = L"Dopplers LLM Play";
    if (g_status.asking) tip += L"\nWaiting for your answer";
    else if (g_status.running) tip += L"\nWorking: " + std::to_wstring(g_status.running);
    else if (g_status.failed) tip += L"\nThe model could not start";
    else if (g_status.loaded) tip += L"\n" + sys::widen(g_status.model);
    else tip += L"\nModel not loaded";
    static std::wstring shown;
    if (!add && icon == g_trayIcon && tip == shown) return;
    NOTIFYICONDATAW n = trayData();
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(icon), IMAGE_ICON,
                                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    copyTo(n.szTip, sizeof n.szTip / sizeof n.szTip[0], tip);
    if (add) {
        if (Shell_NotifyIconW(NIM_ADD, &n)) { n.uVersion = NOTIFYICON_VERSION_4; Shell_NotifyIconW(NIM_SETVERSION, &n); }
        else { g_trayIcon = 0; return; }
    } else if (!Shell_NotifyIconW(NIM_MODIFY, &n)) { g_trayIcon = 0; return; }
    g_trayIcon = icon; shown = tip;
}
void notice(const std::wstring& title, const std::wstring& text) {
    NOTIFYICONDATAW n = trayData();
    n.uFlags = NIF_INFO | NIF_SHOWTIP;
    n.dwInfoFlags = NIIF_USER;
    copyTo(n.szInfoTitle, sizeof n.szInfoTitle / sizeof n.szInfoTitle[0], title);
    copyTo(n.szInfo, sizeof n.szInfo / sizeof n.szInfo[0], text);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

void showWindow() {
    ShowWindow(g_wnd, g_maximised ? SW_SHOWMAXIMIZED : SW_SHOW);
    if (IsIconic(g_wnd)) ShowWindow(g_wnd, SW_RESTORE);
    SetForegroundWindow(g_wnd);
    if (g_ctl) { g_ctl->put_IsVisible(TRUE); fit(); g_ctl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC); }
    browser::windowShown(true);
}
// no taskbar button while hidden: only the tray icon stays
void hideToTray() {
    if (!g_trayIcon) trayUpdate(true);
    if (!g_trayIcon) { ShowWindow(g_wnd, SW_MINIMIZE); return; }     // without a tray the window must stay reachable
    ShowWindow(g_wnd, SW_HIDE);
    if (g_ctl) g_ctl->put_IsVisible(FALSE);
    browser::windowShown(false);
    if (g_hooks.firstHide && g_hooks.firstHide())
        notice(L"Still running", L"Dopplers LLM Play stays here in the tray. Click the icon to open it; right-click to exit.");
}
void quit() {
    if (g_status.running > 0) {
        showWindow();
        if (MessageBoxW(g_wnd, L"Something is still being made. Stop it and exit?", L"Dopplers LLM Play", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    }
    DestroyWindow(g_wnd);
}
void trayMenu(int x, int y) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, kOpen, L"Open");
    if (!g_status.webUrl.empty()) AppendMenuW(m, MF_STRING, kWeb, L"Open the web chat");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, kModel, g_status.loaded ? L"Unload the model" : L"Load the model");
    AppendMenuW(m, MF_STRING, kFolder, L"Open the output folder");
    AppendMenuW(m, MF_STRING | (g_hooks.trayOnClose() ? MF_CHECKED : 0), kToTray, L"Close and minimise to the tray");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, kExit, L"Exit");
    SetMenuDefaultItem(m, kOpen, FALSE);
    SetForegroundWindow(g_wnd);                              // so that the menu closes when clicked elsewhere
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, x, y, 0, g_wnd, nullptr);
    PostMessageW(g_wnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}
// once a second: icon and notices
void tick() {
    const AppStatus before = g_status;
    g_status = g_hooks.status();
    trayUpdate(g_trayIcon == 0);
    if (g_status.reports > before.reports) { notice(L"Scenario", sys::widen(g_status.report)); return; }
    const bool away = !IsWindowVisible(g_wnd) || IsIconic(g_wnd) || GetForegroundWindow() != g_wnd;
    if (!away) return;
    if (g_status.asking && !before.asking) notice(L"Your answer is needed", L"The assistant waits for a permission or a choice.");
    else if (g_status.finished > before.finished && !IsWindowVisible(g_wnd)) notice(L"Done", L"The answer is ready.");
}

// without the WebView2 runtime the chat still works in the default browser
void noWebView(const std::wstring& why) {
    const std::wstring text = L"The Microsoft Edge WebView2 Runtime could not start (" + why +
        L").\n\nYes: open the chat in your web browser (the app keeps running; exit it from the tray).\nNo: open Microsoft's download page for the runtime.";
    const int r = MessageBoxW(g_wnd, text.c_str(), L"Dopplers LLM Play", MB_YESNOCANCEL | MB_ICONWARNING);
    if (r == IDYES) { ShellExecuteW(g_wnd, L"open", g_url.c_str(), nullptr, nullptr, SW_SHOWNORMAL); hideToTray(); }
    if (r == IDNO) ShellExecuteW(g_wnd, L"open", L"https://developer.microsoft.com/microsoft-edge/webview2/", nullptr, nullptr, SW_SHOWNORMAL);
    if (r == IDCANCEL) DestroyWindow(g_wnd);
}

struct ControllerDone : Handler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> {
    ControllerDone() : Handler(kCtlDone) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* c) override {
        if (FAILED(hr) || !c) { noWebView(L"error " + std::to_wstring((unsigned long)hr)); return S_OK; }
        g_ctl = c; c->AddRef();
        c->get_CoreWebView2(&g_view);
        EventRegistrationToken t;
        auto* nav = new NavStarting(); g_view->add_NavigationStarting(nav, &t); nav->Release();
        auto* nw = new NewWindow(); g_view->add_NewWindowRequested(nw, &t); nw->Release();
        auto* mic = new Microphone(); g_view->add_PermissionRequested(mic, &t); mic->Release();
        ICoreWebView2Settings* s = nullptr;
        if (SUCCEEDED(g_view->get_Settings(&s)) && s) { s->put_IsStatusBarEnabled(FALSE); s->put_AreDevToolsEnabled(FALSE); s->Release(); }
        fit();
        g_view->Navigate(g_url.c_str());
        c->put_IsVisible(IsWindowVisible(g_wnd));
        if (IsWindowVisible(g_wnd)) c->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        return S_OK;
    }
};
struct EnvironmentDone : Handler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> {
    EnvironmentDone() : Handler(kEnvDone) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Environment* env) override {
        if (FAILED(hr) || !env) { noWebView(L"error " + std::to_wstring((unsigned long)hr)); return S_OK; }
        auto* done = new ControllerDone();
        env->CreateCoreWebView2Controller(g_wnd, done);
        done->Release();
        return S_OK;
    }
};

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (g_showMessage && m == g_showMessage) { showWindow(); return 0; }
    if (g_taskbarMessage && m == g_taskbarMessage) { g_trayIcon = 0; trayUpdate(true); return 0; }   // Explorer restarted
    switch (m) {
    case browser::kMessage: browser::pump(); return 0;
    case WM_SIZE:
        if (w == SIZE_MAXIMIZED) g_maximised = true;
        else if (w == SIZE_RESTORED) g_maximised = false;
        if (w == SIZE_MINIMIZED && g_hooks.trayOnClose()) { hideToTray(); return 0; }
        if (g_ctl) g_ctl->put_IsVisible(w != SIZE_MINIMIZED);
        browser::windowShown(w != SIZE_MINIMIZED);
        fit(); return 0;
    case WM_MOVE: if (g_ctl) g_ctl->NotifyParentWindowPositionChanged(); return 0;
    case WM_SETFOCUS: if (g_ctl) g_ctl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC); return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {420, 480}; return 0;
    case WM_CLOSE: if (g_hooks.trayOnClose()) hideToTray(); else quit(); return 0;
    case WM_TIMER: tick(); return 0;
    case WM_TRAY:
        switch (LOWORD(l)) {
        case NIN_SELECT: case NIN_KEYSELECT: case NIN_BALLOONUSERCLICK: showWindow(); break;
        case WM_CONTEXTMENU: trayMenu(GET_X_LPARAM(w), GET_Y_LPARAM(w)); break;
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case kOpen: showWindow(); break;
        case kWeb: if (!g_status.webUrl.empty()) openOutside(sys::widen(g_status.webUrl).c_str()); break;
        case kModel: g_hooks.model(!g_status.loaded); break;
        case kFolder: ShellExecuteW(g_wnd, L"explore", sys::widen(g_hooks.outputFolder).c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case kToTray: g_hooks.setTrayOnClose(!g_hooks.trayOnClose()); break;
        case kExit: quit(); break;
        }
        return 0;
    case WM_ENDSESSION: if (w) DestroyWindow(h); return 0;              // Windows is shutting down
    case WM_DESTROY: {
        if (g_hooks.closing) g_hooks.closing();
        browser::shutdown();
        KillTimer(h, 1);
        NOTIFYICONDATAW n = trayData();
        Shell_NotifyIconW(NIM_DELETE, &n); g_trayIcon = 0;
        PostQuitMessage(0); return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}
}  // namespace

void showRunningWindow() {
    HWND w = FindWindowW(L"DopplersLLMPlay", nullptr);
    if (!w) return;
    DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    AllowSetForegroundWindow(pid);
    PostMessageW(w, RegisterWindowMessageW(L"DopplersLLMPlay.Show"), 0, 0);
}

int runWindow(const std::string& url, const std::string& origin, const WindowHooks& hooks, bool startHidden) {
    g_url = sys::widen(url); g_origin = sys::widen(origin); g_hooks = hooks;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HINSTANCE inst = GetModuleHandleW(nullptr);
    g_showMessage = RegisterWindowMessageW(L"DopplersLLMPlay.Show");
    g_taskbarMessage = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSEXW wc = {sizeof wc};
    wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"DopplersLLMPlay";
    wc.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED);
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(20, 22, 27));
    RegisterClassExW(&wc);
    RECT area; SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    const int w = (int)((area.right - area.left) * 0.8), hgt = (int)((area.bottom - area.top) * 0.85);
    g_wnd = CreateWindowExW(0, wc.lpszClassName, L"Dopplers LLM Play", WS_OVERLAPPEDWINDOW,
                            area.left + (area.right - area.left - w) / 2, area.top + (area.bottom - area.top - hgt) / 2, w, hgt,
                            nullptr, nullptr, inst, nullptr);
    g_status = g_hooks.status();
    trayUpdate(true);
    if (!startHidden || !g_trayIcon) ShowWindow(g_wnd, startHidden ? SW_SHOWMINNOACTIVE : SW_SHOW);
    SetTimer(g_wnd, 1, 1000, nullptr);

    using CreateEnv = HRESULT(STDAPICALLTYPE*)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
                                               ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
    HMODULE loader = LoadLibraryW(sys::widen(sys::join(sys::dataDir(), "WebView2Loader.dll")).c_str());
    CreateEnv create = loader ? (CreateEnv)(void*)GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions") : nullptr;
    if (loader) browser::start(g_wnd, loader, g_origin);
    if (!create) noWebView(L"DATA\\WebView2Loader.dll is missing");
    else {
        const std::wstring profile = sys::widen(sys::join(sys::dataDir(), "webview"));
        auto* done = new EnvironmentDone();
        // hands-free talk starts with the program: its sound must not wait for a click. Only for our own page,
        // so what the loader reads is put back before the browser panel makes its own.
        wchar_t had[2048] = L"";
        const DWORD got = GetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", had, 2048);
        const std::wstring before = got && got < 2048 ? had : L"";
        SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", (before + L" --autoplay-policy=no-user-gesture-required").c_str());
        const HRESULT hr = create(nullptr, profile.c_str(), nullptr, done);
        SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", before.empty() ? nullptr : before.c_str());
        done->Release();
        if (FAILED(hr)) noWebView(L"error " + std::to_wstring((unsigned long)hr));
    }
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (g_ctl) { g_ctl->Close(); g_ctl->Release(); g_ctl = nullptr; }
    if (g_view) { g_view->Release(); g_view = nullptr; }
    CoUninitialize();
    return 0;
}

std::string pickPath(const std::string& kind) {
    std::string result;
    std::thread([&result, &kind] {                   // the dialog needs its own single-threaded apartment
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return;
        IFileOpenDialog* d = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void**)&d)) && d) {
            DWORD o = 0;
            d->GetOptions(&o);
            const COMDLG_FILTERSPEC model = {L"Model files (*.gguf;*.strata)", L"*.gguf;*.strata"}, cert = {L"Certificate files (*.pfx;*.p12)", L"*.pfx;*.p12"};
            if (kind == "model") d->SetFileTypes(1, &model);
            if (kind == "certificate") d->SetFileTypes(1, &cert);
            const COMDLG_FILTERSPEC image = {L"Image models (*.safetensors;*.ckpt;*.gguf)", L"*.safetensors;*.ckpt;*.gguf"}, program = {L"Programs (*.exe)", L"*.exe"};
            if (kind == "image") d->SetFileTypes(1, &image);
            if (kind == "program") d->SetFileTypes(1, &program);
            d->SetOptions(o | FOS_FORCEFILESYSTEM | (kind == "folder" ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
            IShellItem* item = nullptr;
            if (SUCCEEDED(d->Show(FindWindowW(L"DopplersLLMPlay", nullptr))) && SUCCEEDED(d->GetResult(&item)) && item) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) { result = sys::narrow(path); CoTaskMemFree(path); }
                item->Release();
            }
            d->Release();
        }
        CoUninitialize();
    }).join();
    return result;
}

void setDarkTitle(bool dark) {
    HWND w = FindWindowW(L"DopplersLLMPlay", nullptr);
    if (!w) return;
    const BOOL v = dark;
    if (DwmSetWindowAttribute(w, 20, &v, sizeof v) != S_OK) DwmSetWindowAttribute(w, 19, &v, sizeof v);   // 19: older Windows 10
    SetWindowPos(w, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}
