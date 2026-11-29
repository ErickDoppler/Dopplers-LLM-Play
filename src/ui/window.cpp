#include "ui/window.h"
#include "util/sys.h"
#include <shellapi.h>
#include <objbase.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <thread>
#include "WebView2.h"

namespace {
// interface ids from WebView2.h (MinGW has no __uuidof for them)
const IID kEnvDone = {0x4e8a3389, 0xc9d8, 0x4bd2, {0xb6, 0xb5, 0x12, 0x4f, 0xee, 0x6c, 0xc1, 0x4d}};
const IID kCtlDone = {0x6c4819f3, 0xc9b7, 0x4260, {0x81, 0x27, 0xc9, 0xf5, 0xbd, 0xe7, 0xf6, 0x8c}};
const IID kNavStart = {0x9adbe429, 0xf36d, 0x432b, {0x9d, 0xdc, 0xf8, 0x88, 0x1f, 0xbd, 0x76, 0xe3}};
const IID kNewWin = {0xd4c185fe, 0xc81c, 0x4989, {0x97, 0xaf, 0x2d, 0x3f, 0xa7, 0xab, 0x56, 0x51}};

HWND g_wnd = nullptr;
ICoreWebView2Controller* g_ctl = nullptr;
ICoreWebView2* g_view = nullptr;
std::wstring g_url, g_origin;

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

void fit() { if (g_ctl) { RECT r; GetClientRect(g_wnd, &r); g_ctl->put_Bounds(r); } }

// without the WebView2 runtime the chat still works in the default browser
void noWebView(const std::wstring& why) {
    const std::wstring text = L"The Microsoft Edge WebView2 Runtime could not start (" + why +
        L").\n\nYes: open the chat in your web browser (keep this window open).\nNo: open Microsoft's download page for the runtime.";
    const int r = MessageBoxW(g_wnd, text.c_str(), L"Dopplers LLM Play", MB_YESNOCANCEL | MB_ICONWARNING);
    if (r == IDYES) ShellExecuteW(g_wnd, L"open", g_url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (r == IDNO) ShellExecuteW(g_wnd, L"open", L"https://developer.microsoft.com/microsoft-edge/webview2/", nullptr, nullptr, SW_SHOWNORMAL);
    if (r == IDCANCEL) DestroyWindow(g_wnd);
    else SetWindowTextW(g_wnd, L"Dopplers LLM Play - running (close this window to stop)");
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
        ICoreWebView2Settings* s = nullptr;
        if (SUCCEEDED(g_view->get_Settings(&s)) && s) { s->put_IsStatusBarEnabled(FALSE); s->put_AreDevToolsEnabled(FALSE); s->Release(); }
        fit();
        g_view->Navigate(g_url.c_str());
        c->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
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
    switch (m) {
    case WM_SIZE: if (g_ctl) g_ctl->put_IsVisible(w != SIZE_MINIMIZED); fit(); return 0;
    case WM_MOVE: if (g_ctl) g_ctl->NotifyParentWindowPositionChanged(); return 0;
    case WM_SETFOCUS: if (g_ctl) g_ctl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC); return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {420, 480}; return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}  // namespace

int runWindow(const std::string& url, const std::string& origin) {
    g_url = sys::widen(url); g_origin = sys::widen(origin);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = {sizeof wc};
    wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"DopplersLLMPlay";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1)); wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(20, 22, 27));
    RegisterClassExW(&wc);
    RECT area; SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    const int w = (int)((area.right - area.left) * 0.8), hgt = (int)((area.bottom - area.top) * 0.85);
    g_wnd = CreateWindowExW(0, wc.lpszClassName, L"Dopplers LLM Play", WS_OVERLAPPEDWINDOW,
                            area.left + (area.right - area.left - w) / 2, area.top + (area.bottom - area.top - hgt) / 2, w, hgt,
                            nullptr, nullptr, inst, nullptr);
    ShowWindow(g_wnd, SW_SHOW);

    using CreateEnv = HRESULT(STDAPICALLTYPE*)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
                                               ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
    HMODULE loader = LoadLibraryW(sys::widen(sys::join(sys::dataDir(), "WebView2Loader.dll")).c_str());
    CreateEnv create = loader ? (CreateEnv)(void*)GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions") : nullptr;
    if (!create) noWebView(L"DATA\\WebView2Loader.dll is missing");
    else {
        const std::wstring profile = sys::widen(sys::join(sys::dataDir(), "webview"));
        auto* done = new EnvironmentDone();
        const HRESULT hr = create(nullptr, profile.c_str(), nullptr, done);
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
            const COMDLG_FILTERSPEC model = {L"Model files (*.gguf)", L"*.gguf"}, cert = {L"Certificate files (*.pfx;*.p12)", L"*.pfx;*.p12"};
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
