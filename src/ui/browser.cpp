#include "ui/browser.h"
#include "util/sys.h"
#include <objbase.h>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>
#include "WebView2.h"

namespace browser {
namespace {

// What the page reports while the user acts on it. It is put into every document.
const char* kRecorder = R"JS((() => {
  if (window.__llmplayRec) return; window.__llmplayRec = true;
  const esc = v => CSS.escape(v), one = s => { try { return document.querySelectorAll(s).length === 1; } catch (e) { return false; } };
  const selector = el => {
    if (el.id && one('#' + esc(el.id))) return '#' + esc(el.id);
    const tag = el.tagName.toLowerCase();
    for (const a of ['data-testid', 'data-test', 'name', 'aria-label', 'placeholder', 'title']) {
      const v = el.getAttribute(a);
      if (v && one(tag + '[' + a + '="' + v.replace(/["\\]/g, '\\$&') + '"]')) return tag + '[' + a + '="' + v.replace(/["\\]/g, '\\$&') + '"]';
    }
    const path = [];
    for (let e = el; e && e.nodeType === 1 && e !== document.documentElement; e = e.parentElement) {
      if (e.id && one('#' + esc(e.id))) { path.unshift('#' + esc(e.id)); break; }
      let n = 1; for (let s = e.previousElementSibling; s; s = s.previousElementSibling) if (s.tagName === e.tagName) n++;
      path.unshift(e.tagName.toLowerCase() + ':nth-of-type(' + n + ')');
    }
    return path.join(' > ');
  };
  const label = el => (el.innerText || (/^(button|submit|reset)$/.test(el.type) ? el.value : '') || el.getAttribute('aria-label') ||
                       el.getAttribute('placeholder') || el.getAttribute('title') || el.getAttribute('alt') || el.getAttribute('name') || '').trim().replace(/\s+/g, ' ').slice(0, 80);
  const send = step => { try { window.llmplayStep(JSON.stringify(step)); } catch (e) {} };
  const typed = el => ({ do: 'type', selector: selector(el), text: label(el), value: el.isContentEditable ? el.innerText : el.value, secret: el.type === 'password' });
  const writable = el => el.tagName === 'TEXTAREA' || el.isContentEditable || (el.tagName === 'INPUT' && !/^(button|submit|reset|checkbox|radio|file|image|range|color)$/.test(el.type));
  addEventListener('click', e => {
    if (!e.isTrusted || !(e.target instanceof Element)) return;
    const el = e.target.closest('a,button,input,select,textarea,label,summary,[role],[onclick]') || e.target;
    if (writable(el) || el.tagName === 'SELECT' || el.tagName === 'OPTION') return;
    if (el === document.body || el === document.documentElement) return;   // a click beside everything
    if (el.tagName === 'INPUT' && e.detail === 0) return;   // the click a form makes by itself on Enter
    if (el.tagName === 'BUTTON' && e.detail === 0) return;
    send({ do: 'click', selector: selector(el), text: label(el) });
  }, true);
  addEventListener('change', e => {
    const el = e.target; if (!e.isTrusted) return;
    if (el.tagName === 'SELECT') send({ do: 'select', selector: selector(el), text: label(el), value: el.value });
    else if (writable(el)) send(typed(el));
  }, true);
  addEventListener('keydown', e => {
    if (!e.isTrusted || e.key !== 'Enter' || e.shiftKey || e.target.tagName !== 'INPUT') return;
    send(typed(e.target)); send({ do: 'press', key: 'Enter' });
  }, true);
})())JS";

struct Request { std::string id, method, url, type, mime, post, failed; int status = 0; bool hasPost = false; Json sent, got; };

struct Tab {
    int id = 0;
    ICoreWebView2Controller* ctl = nullptr;
    ICoreWebView2* view = nullptr;
    std::deque<Request> log;                       // guarded by g_m
    bool ready = false;                            // the recorder is in place
    std::wstring to;                               // the address asked for before that
};

HWND g_window = nullptr;
HWND g_off = nullptr;                              // off the screen: where a hidden page is drawn for its picture
HWND g_appView = nullptr;                          // the chat's own view: the pages lie above it
DWORD g_uiThread = 0;
ICoreWebView2Environment* g_env = nullptr;
void* g_loader = nullptr;
std::wstring g_appOrigin;
HANDLE g_gone = nullptr;                           // set when the window goes: nobody waits any longer
std::atomic<bool> g_alive{false}, g_recording{false};
std::atomic<long long> g_acted{0};

std::mutex g_m;                                    // tabs' list, logs, steps, the queue
std::deque<std::function<void()>> g_queue;
std::vector<std::shared_ptr<Tab>> g_tabs;
int g_active = 0, g_nextId = 1;
Json g_steps = Json::array(), g_state = Json::object();
RECT g_place = {0, 0, 0, 0};
bool g_placed = false, g_windowShown = true;
std::atomic<int> g_reveal{0}, g_address{0};

bool actedLately() { return GetTickCount64() - g_acted.load() < 8000; }

// ---------------------------------------------------------------- running on the window thread
struct Wait {
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool ok = false;
    std::string text;
    ~Wait() { CloseHandle(done); }
    void finish(bool good, const std::string& t = "") { ok = good; text = t; SetEvent(done); }
};
using WaitPtr = std::shared_ptr<Wait>;

void post(std::function<void()> fn) {
    { std::lock_guard<std::mutex> g(g_m); g_queue.push_back(std::move(fn)); }
    PostMessageW(g_window, kMessage, 0, 0);
}
bool await(const WaitPtr& w, int ms) {
    HANDLE h[2] = {w->done, g_gone};
    return WaitForMultipleObjects(2, h, FALSE, (DWORD)ms) == WAIT_OBJECT_0;
}

std::shared_ptr<Tab> activeTab() {
    std::lock_guard<std::mutex> g(g_m);
    for (auto& t : g_tabs) if (t->id == g_active) return t;
    return nullptr;
}

// ---------------------------------------------------------------- event handlers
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

std::string taken(LPWSTR s) {
    const std::string r = s ? sys::narrow(s) : std::string();
    CoTaskMemFree(s);
    return r;
}

struct CdpDone : Handler<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler> {
    std::function<void(HRESULT, const std::string&)> fn;
    explicit CdpDone(std::function<void(HRESULT, const std::string&)> f)
        : Handler(IID_ICoreWebView2CallDevToolsProtocolMethodCompletedHandler), fn(std::move(f)) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, LPCWSTR json) override { if (fn) fn(hr, json ? sys::narrow(json) : std::string()); return S_OK; }
};
void call(ICoreWebView2* view, const std::string& method, const Json& params, std::function<void(HRESULT, const std::string&)> fn = nullptr) {
    auto* h = new CdpDone(std::move(fn));
    const HRESULT hr = view->CallDevToolsProtocolMethod(sys::widen(method).c_str(), sys::widen(params.isNull() ? "{}" : params.dump()).c_str(), h);
    if (FAILED(hr) && h->fn) h->fn(hr, "");
    h->Release();
}

Request* find(Tab& t, const std::string& id) {
    for (auto it = t.log.rbegin(); it != t.log.rend(); ++it) if (it->id == id) return &*it;
    return nullptr;
}

void event(int tabId, const std::string& name, const Json& p) {
    if (name == "Runtime.bindingCalled") {
        if (!g_recording || p.str("name") != "llmplayStep") return;
        bool ok = false;
        const Json s = Json::parse(p.str("payload"), &ok);
        if (!ok || s.t != Json::Obj) return;
        std::lock_guard<std::mutex> g(g_m);
        // Enter and the change it causes report the same typing twice
        if (s.str("do") == "type")
            for (size_t i = g_steps.a.size(); i-- > 0 && i + 3 >= g_steps.a.size();)
                if (g_steps.a[i].str("do") == "type" && g_steps.a[i].str("selector") == s.str("selector") && g_steps.a[i].str("value") == s.str("value")) return;
        if (g_steps.a.size() < 500) g_steps.push(s);
        return;
    }
    std::shared_ptr<Tab> tab;
    { std::lock_guard<std::mutex> g(g_m); for (auto& t : g_tabs) if (t->id == tabId) tab = t; }
    if (!tab) return;
    if (name == "Page.javascriptDialogOpening") {          // a question box would stop the assistant's work
        if (!actedLately() || !tab->view) return;
        Json a = Json::object(); a["accept"] = p.str("type") == "alert" || p.str("type") == "beforeunload";
        call(tab->view, "Page.handleJavaScriptDialog", a);
        return;
    }
    std::lock_guard<std::mutex> g(g_m);
    const std::string id = p.str("requestId");
    if (name == "Network.requestWillBeSent") {
        const Json& rq = p.get("request");
        if (rq.str("url").rfind("data:", 0) == 0) return;
        Request r;
        r.id = id; r.method = rq.str("method"); r.url = rq.str("url"); r.type = p.str("type");
        r.sent = rq.get("headers"); r.post = rq.str("postData").substr(0, 200000); r.hasPost = rq.boolean("hasPostData", false);
        tab->log.push_back(std::move(r));
        while (tab->log.size() > 600) tab->log.pop_front();
    } else if (Request* r = find(*tab, id)) {
        if (name == "Network.responseReceived") {
            const Json& rs = p.get("response");
            r->status = rs.integer("status", 0); r->mime = rs.str("mimeType"); r->got = rs.get("headers");
        } else if (name == "Network.loadingFailed") r->failed = p.str("errorText");
    }
}

struct CdpEvent : Handler<ICoreWebView2DevToolsProtocolEventReceivedEventHandler> {
    int tab; std::string name;
    CdpEvent(int t, const std::string& n) : Handler(IID_ICoreWebView2DevToolsProtocolEventReceivedEventHandler), tab(t), name(n) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* a) override {
        LPWSTR json = nullptr; a->get_ParameterObjectAsJson(&json);
        event(tab, name, Json::parse(taken(json)));
        return S_OK;
    }
};

// pages only: no files of this PC, no other programs, and never the app's own address
bool allowedAddress(const std::wstring& u) {
    if (u.rfind(L"about:", 0) == 0) return true;
    if (u.rfind(L"http://", 0) != 0 && u.rfind(L"https://", 0) != 0) return false;
    const size_t colon = g_appOrigin.rfind(L':');
    if (colon != std::wstring::npos) {
        const std::wstring port = g_appOrigin.substr(colon);
        for (const wchar_t* host : {L"http://127.0.0.1", L"http://localhost", L"http://[::1]"}) if (u.rfind(host + port, 0) == 0) return false;
    }
    return true;
}
struct NavStarting : Handler<ICoreWebView2NavigationStartingEventHandler> {
    NavStarting() : Handler(IID_ICoreWebView2NavigationStartingEventHandler) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a) override {
        LPWSTR uri = nullptr; a->get_Uri(&uri);
        if (uri && !allowedAddress(uri)) a->put_Cancel(TRUE);
        CoTaskMemFree(uri); return S_OK;
    }
};
struct Downloading : Handler<ICoreWebView2DownloadStartingEventHandler> {
    Downloading() : Handler(IID_ICoreWebView2DownloadStartingEventHandler) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* a) override {
        if (actedLately()) a->put_Cancel(TRUE);    // downloads are the user's own, or asked for by download_file
        return S_OK;
    }
};

void createTab(const std::wstring& url, WaitPtr w);
struct NewWindow : Handler<ICoreWebView2NewWindowRequestedEventHandler> {
    NewWindow() : Handler(IID_ICoreWebView2NewWindowRequestedEventHandler) {}
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) override {
        LPWSTR uri = nullptr; a->get_Uri(&uri);
        a->put_Handled(TRUE);
        if (uri && allowedAddress(uri) && g_tabs.size() < 8) createTab(uri, nullptr);
        CoTaskMemFree(uri); return S_OK;
    }
};

// ---------------------------------------------------------------- tabs (window thread)
void arrange() {
    for (auto& t : g_tabs) {
        if (!t->ctl) continue;
        const bool show = g_placed && g_windowShown && t->id == g_active;
        // a page that is not shown still needs a size to be laid out
        RECT r = g_place;
        if (r.right - r.left < 50 || r.bottom - r.top < 50) r = {0, 0, 1000, 800};
        t->ctl->put_Bounds(r);
        t->ctl->put_IsVisible(show);
    }
}

void refresh() {                                   // the titles and addresses other threads may read
    Json tabs = Json::array();
    for (auto& t : g_tabs) {
        if (!t->view) continue;
        LPWSTR u = nullptr, title = nullptr;
        t->view->get_Source(&u); t->view->get_DocumentTitle(&title);
        std::string address = taken(u);
        if (address == "about:blank") address.clear();
        Json o = Json::object(); o["id"] = t->id; o["url"] = address; o["title"] = taken(title); o["active"] = t->id == g_active;
        tabs.push(o);
    }
    std::lock_guard<std::mutex> g(g_m);
    g_state["tabs"] = tabs;
}

struct ControllerDone : Handler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> {
    std::wstring url; WaitPtr w;
    ControllerDone(const std::wstring& u, WaitPtr wait) : Handler(IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler), url(u), w(std::move(wait)) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* c) override {
        if (FAILED(hr) || !c) { if (w) w->finish(false, "the browser view could not be made"); return S_OK; }
        auto t = std::make_shared<Tab>();
        t->ctl = c; c->AddRef();
        c->get_CoreWebView2(&t->view);
        t->id = g_nextId++;
        // a new child window comes below the older ones: the chat's view goes to the bottom
        if (g_appView) SetWindowPos(g_appView, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        { std::lock_guard<std::mutex> g(g_m); g_tabs.push_back(t); g_active = t->id; }
        EventRegistrationToken token;
        auto* nav = new NavStarting(); t->view->add_NavigationStarting(nav, &token); nav->Release();
        auto* nw = new NewWindow(); t->view->add_NewWindowRequested(nw, &token); nw->Release();
        ICoreWebView2_4* four = nullptr;
        if (SUCCEEDED(t->view->QueryInterface(IID_ICoreWebView2_4, (void**)&four)) && four) {
            auto* dl = new Downloading(); four->add_DownloadStarting(dl, &token); dl->Release(); four->Release();
        }
        for (const char* name : {"Network.requestWillBeSent", "Network.responseReceived", "Network.loadingFailed",
                                 "Runtime.bindingCalled", "Page.javascriptDialogOpening"}) {
            ICoreWebView2DevToolsProtocolEventReceiver* r = nullptr;
            if (FAILED(t->view->GetDevToolsProtocolEventReceiver(sys::widen(name).c_str(), &r)) || !r) continue;
            auto* h = new CdpEvent(t->id, name); r->add_DevToolsProtocolEventReceived(h, &token); h->Release(); r->Release();
        }
        call(t->view, "Network.enable", Json());
        call(t->view, "Page.enable", Json());
        call(t->view, "Runtime.enable", Json());
        Json binding = Json::object(); binding["name"] = "llmplayStep";
        call(t->view, "Runtime.addBinding", binding);
        Json script = Json::object(); script["source"] = kRecorder;
        // the page is opened when the recorder is in place
        ICoreWebView2* view = t->view;
        WaitPtr wait = w;
        t->to = url;
        call(view, "Page.addScriptToEvaluateOnNewDocument", script, [view, t, wait](HRESULT, const std::string&) {
            t->ready = true;
            if (!t->to.empty() && t->view) view->Navigate(t->to.c_str());
            if (wait) wait->finish(true);
        });
        arrange();
        refresh();
        return S_OK;
    }
};

void makeController(const std::wstring& url, WaitPtr w) {
    auto* done = new ControllerDone(url, w);
    if (FAILED(g_env->CreateCoreWebView2Controller(g_window, done)) && w) w->finish(false, "the browser view could not be made");
    done->Release();
}
struct EnvironmentDone : Handler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> {
    std::wstring url; WaitPtr w;
    EnvironmentDone(const std::wstring& u, WaitPtr wait) : Handler(IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler), url(u), w(std::move(wait)) {}
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Environment* env) override {
        if (FAILED(hr) || !env) { if (w) w->finish(false, "the browser could not start"); return S_OK; }
        if (!g_env) { g_env = env; env->AddRef(); }
        makeController(url, w);
        return S_OK;
    }
};

void createTab(const std::wstring& url, WaitPtr w) {
    if (!g_appView) g_appView = GetWindow(g_window, GW_CHILD);    // still the only one
    if (g_env) { makeController(url, w); return; }
    using CreateEnv = HRESULT(STDAPICALLTYPE*)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
                                               ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
    CreateEnv create = g_loader ? (CreateEnv)(void*)GetProcAddress((HMODULE)g_loader, "CreateCoreWebView2EnvironmentWithOptions") : nullptr;
    if (!create) { if (w) w->finish(false, "the WebView2 runtime is not there"); return; }
    const std::wstring profile = sys::widen(sys::join(sys::dataDir(), "browser"));
    auto* done = new EnvironmentDone(url, w);
    if (FAILED(create(nullptr, profile.c_str(), nullptr, done)) && w) w->finish(false, "the browser could not start");
    done->Release();
}

std::wstring address(const std::string& text) {
    std::string u = sys::trim(text);
    if (u.empty()) return L"";
    const std::string l = sys::lower(u);
    if (l.rfind("http://", 0) != 0 && l.rfind("https://", 0) != 0 && l.rfind("about:", 0) != 0) {
        const bool local = l.rfind("localhost", 0) == 0 || l.rfind("127.0.0.1", 0) == 0;
        u = (local ? "http://" : "https://") + u;
    }
    return sys::widen(u);
}

}  // namespace

// ---------------------------------------------------------------- window thread
void start(HWND window, void* loader, const std::wstring& appOrigin) {
    g_window = window; g_loader = loader; g_appOrigin = appOrigin;
    g_uiThread = GetCurrentThreadId();
    g_gone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_alive = true;
}
void pump() {
    for (;;) {
        std::function<void()> fn;
        { std::lock_guard<std::mutex> g(g_m); if (g_queue.empty()) return; fn = std::move(g_queue.front()); g_queue.pop_front(); }
        if (g_alive) fn();
    }
}
void windowShown(bool shownNow) { g_windowShown = shownNow; if (g_alive) arrange(); }
void shutdown() {
    if (!g_alive) return;
    g_alive = false;
    SetEvent(g_gone);
    for (auto& t : g_tabs) { if (t->ctl) { t->ctl->Close(); t->ctl->Release(); t->ctl = nullptr; } if (t->view) { t->view->Release(); t->view = nullptr; } }
    if (g_env) { g_env->Release(); g_env = nullptr; }
}

// ---------------------------------------------------------------- any other thread
bool available() { return g_alive; }

Json state() {
    if (!g_alive) return Json();
    if (GetCurrentThreadId() != g_uiThread) {          // the titles change by themselves
        auto w = std::make_shared<Wait>();
        post([w] { refresh(); w->finish(true); });
        await(w, 500);
    }
    std::lock_guard<std::mutex> g(g_m);
    Json s = g_state;
    if (s.get("tabs").isNull()) s["tabs"] = Json::array();
    s["recording"] = g_recording.load(); s["reveal"] = g_reveal.load(); s["address"] = g_address.load();
    return s;
}

void reveal() { g_reveal++; }

bool open(const std::string& url, bool newTab, std::string& err, bool quiet) {
    if (!g_alive) { err = "the browser works only in the app's own window"; return false; }
    const std::wstring to = address(url);
    if (!to.empty() && !allowedAddress(to)) { err = "this address cannot be opened here (only http and https pages)"; return false; }
    if (!quiet) { g_reveal++; if (to.empty()) g_address++; }
    auto w = std::make_shared<Wait>();
    post([w, to, newTab] {
        std::shared_ptr<Tab> t = activeTab();
        if (!t || (newTab && g_tabs.size() < 8)) { createTab(to, w); return; }
        if (!to.empty()) { if (t->ready) t->view->Navigate(to.c_str()); else t->to = to; }
        w->finish(true);
    });
    if (!await(w, 30000)) { err = "the browser does not answer"; return false; }
    if (!w->ok) { err = w->text; return false; }
    if (!to.empty()) { Sleep(300); settle(20000); }
    return true;
}

bool selectTab(int id) {
    auto w = std::make_shared<Wait>();
    post([w, id] {
        bool found = false;
        { std::lock_guard<std::mutex> g(g_m); for (auto& t : g_tabs) if (t->id == id) { g_active = id; found = true; } }
        arrange(); refresh(); w->finish(found);
    });
    return g_alive && await(w, 5000) && w->ok;
}

bool closeTab(int id) {
    auto w = std::make_shared<Wait>();
    post([w, id] {
        std::shared_ptr<Tab> gone;
        {
            std::lock_guard<std::mutex> g(g_m);
            for (size_t i = 0; i < g_tabs.size(); i++)
                if (g_tabs[i]->id == id) {
                    gone = g_tabs[i]; g_tabs.erase(g_tabs.begin() + i);
                    if (g_active == id) g_active = g_tabs.empty() ? 0 : g_tabs[i ? i - 1 : 0]->id;
                    break;
                }
        }
        if (gone && gone->ctl) { gone->ctl->Close(); gone->ctl->Release(); gone->ctl = nullptr; }
        if (gone && gone->view) { gone->view->Release(); gone->view = nullptr; }
        arrange(); refresh(); w->finish((bool)gone);
    });
    return g_alive && await(w, 5000) && w->ok;
}

void history(const std::string& way) {
    if (!g_alive) return;
    post([way] {
        std::shared_ptr<Tab> t = activeTab();
        if (!t) return;
        if (way == "back") t->view->GoBack();
        else if (way == "forward") t->view->GoForward();
        else t->view->Reload();
    });
}

void place(int x, int y, int w, int h, bool visible) {
    if (!g_alive) return;
    post([=] {
        g_place = {x, y, x + w, y + h};
        g_placed = visible;
        arrange();
    });
}
bool shown() { return g_placed && g_windowShown; }

std::string snapshot() {
    if (!g_alive) return "";
    // a page that is not on the screen draws nothing: it goes into a window beyond the screen's edge for a moment
    std::shared_ptr<Tab> moved;
    if (!shown()) {
        auto w = std::make_shared<Wait>();
        auto tab = std::make_shared<std::shared_ptr<Tab>>();
        post([w, tab] {
            std::shared_ptr<Tab> t = activeTab();
            if (!t || !t->ctl) { w->finish(false); return; }
            if (!g_off) g_off = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, -32000, -32000, 1000, 800,
                                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            ShowWindow(g_off, SW_SHOWNOACTIVATE);
            t->ctl->put_ParentWindow(g_off);
            t->ctl->put_Bounds(RECT{0, 0, 1000, 800});
            t->ctl->put_IsVisible(TRUE);
            *tab = t;
            w->finish(true);
        });
        if (!await(w, 5000) || !w->ok) return "";
        moved = *tab;
        Sleep(400);
    }
    Json p = Json::object(), r; std::string err;
    p["format"] = "jpeg"; p["quality"] = 55;
    const std::string out = cdp("Page.captureScreenshot", p, r, err, 8000) ? r.str("data") : std::string();
    if (moved) {
        auto w = std::make_shared<Wait>();
        post([w, moved] {
            if (moved->ctl) { moved->ctl->put_ParentWindow(g_window); arrange(); }
            ShowWindow(g_off, SW_HIDE);
            w->finish(true);
        });
        await(w, 5000);
    }
    return out;
}

bool cdp(const std::string& method, const Json& params, Json& result, std::string& err, int timeoutMs) {
    if (!g_alive) { err = "the browser works only in the app's own window"; return false; }
    auto w = std::make_shared<Wait>();
    post([w, method, params] {
        std::shared_ptr<Tab> t = activeTab();
        if (!t) { w->finish(false, "no page is open"); return; }
        call(t->view, method, params, [w](HRESULT hr, const std::string& json) { w->finish(SUCCEEDED(hr), json); });
    });
    if (!await(w, timeoutMs)) { err = "the page does not answer"; return false; }
    if (!w->ok) { err = w->text.empty() ? "the browser refused " + method : w->text; return false; }
    result = Json::parse(w->text);
    return true;
}

bool eval(const std::string& script, Json& value, std::string& err, int timeoutMs) {
    Json p = Json::object(), r;
    p["expression"] = script; p["returnByValue"] = true; p["awaitPromise"] = true; p["userGesture"] = true;
    if (!cdp("Runtime.evaluate", p, r, err, timeoutMs)) return false;
    const Json& x = r.get("exceptionDetails");
    if (!x.isNull()) {
        err = x.get("exception").str("description", x.str("text", "the script failed"));
        return false;
    }
    value = r.get("result").get("value");
    return true;
}

void settle(int ms) {
    const unsigned long long until = GetTickCount64() + ms;
    int quiet = 0;
    while (g_alive && GetTickCount64() < until && quiet < 2) {
        Json v; std::string err;
        const bool loaded = eval("document.readyState === 'complete'", v, err, 3000) && v.boolean(false);
        quiet = loaded ? quiet + 1 : 0;
        Sleep(200);
    }
}

std::string url() {
    const Json s = state();
    for (auto& t : s.get("tabs").a) if (t.boolean("active", false)) return t.str("url");
    return "";
}

void acting() { g_acted = (long long)GetTickCount64(); }

Json requests(const std::string& filter, int most) {
    Json out = Json::array();
    std::shared_ptr<Tab> t = activeTab();
    if (!t) return out;
    const std::string want = sys::lower(filter);
    std::lock_guard<std::mutex> g(g_m);
    std::vector<const Request*> hits;
    for (auto& r : t->log)
        if (want.empty() || sys::lower(r.method + " " + r.url + " " + r.type + " " + std::to_string(r.status)).find(want) != std::string::npos) hits.push_back(&r);
    for (size_t i = hits.size() > (size_t)most ? hits.size() - most : 0; i < hits.size(); i++) {
        const Request& r = *hits[i];
        Json o = Json::object();
        o["id"] = r.id; o["method"] = r.method; o["url"] = r.url; o["type"] = r.type; o["status"] = r.status;
        if (!r.failed.empty()) o["failed"] = r.failed;
        out.push(o);
    }
    return out;
}

bool request(const std::string& id, Json& out, std::string& err) {
    std::shared_ptr<Tab> t = activeTab();
    if (!t) { err = "no page is open"; return false; }
    bool wantPost = false;
    {
        std::lock_guard<std::mutex> g(g_m);
        const Request* r = find(*t, id);
        if (!r) { err = "there is no such request in the log"; return false; }
        out = Json::object();
        out["id"] = r->id; out["method"] = r->method; out["url"] = r->url; out["type"] = r->type; out["status"] = r->status;
        out["requestHeaders"] = r->sent; out["responseHeaders"] = r->got; out["mime"] = r->mime;
        if (!r->failed.empty()) out["failed"] = r->failed;
        if (!r->post.empty()) out["body"] = r->post;
        wantPost = r->post.empty() && r->hasPost;
    }
    Json p = Json::object(), r;
    p["requestId"] = id;
    std::string e;
    if (wantPost && cdp("Network.getRequestPostData", p, r, e, 5000)) out["body"] = r.str("postData");
    if (cdp("Network.getResponseBody", p, r, e, 5000))
        out["responseBody"] = r.boolean("base64Encoded", false) ? std::string("[not text]") : r.str("body");
    return true;
}

void record(bool on) {
    if (on) {
        std::lock_guard<std::mutex> g(g_m);
        g_steps = Json::array();
    }
    g_recording = on;
    if (on) { Json v; std::string err; eval(kRecorder, v, err, 3000); }     // a page opened before the recorder
}
bool recording() { return g_recording; }
Json recorded() { std::lock_guard<std::mutex> g(g_m); return g_steps; }

}  // namespace browser
