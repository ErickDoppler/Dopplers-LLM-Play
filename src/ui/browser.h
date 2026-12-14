// The browser panel: WebView2 views with tabs inside the app's window, driven through the DevTools protocol.
// It has its own profile (DATA\browser), so pages never see the app's cookie. Everything except the calls marked
// "window thread" may be called from any other thread and waits for the result.
#pragma once
#include <windows.h>
#include <string>
#include "util/json.h"

namespace browser {
// window thread
void start(HWND window, void* loader, const std::wstring& appOrigin);   // loader: WebView2Loader.dll
void pump();                                       // the window got kMessage
void windowShown(bool shown);
void shutdown();
const UINT kMessage = WM_APP + 2;

bool available();                                  // false without a window (--serve)
// {tabs:[{id,title,url,active}], recording, reveal, address}
Json state();
// url "" opens a blank page and highlights the address bar; waits until the page has loaded
// quiet: a run in the background, which does not show the panel or take the keyboard
bool open(const std::string& url, bool newTab, std::string& err, bool quiet = false);
bool selectTab(int id);
bool closeTab(int id);
void history(const std::string& way);              // back, forward, reload
void place(int x, int y, int w, int h, bool visible);   // where the panel is, in window pixels
bool shown();                                      // the panel is on screen
void reveal();                                     // ask the page to show the panel

// DevTools protocol on the active tab
bool cdp(const std::string& method, const Json& params, Json& result, std::string& err, int timeoutMs = 20000);
// runs JavaScript in the page and gives its value
bool eval(const std::string& script, Json& value, std::string& err, int timeoutMs = 20000);
void settle(int ms = 15000);                       // waits until the page is loaded and quiet
// a JPEG of the active tab in base64, also while the panel or the window is hidden; "" when it cannot be taken
std::string snapshot();
std::string url();                                 // of the active tab, "" when none
void acting();                                     // the assistant works on the page: no downloads, no dialogs

// network log of the active tab
Json requests(const std::string& filter, int most);         // [{id,method,url,status,type}]
bool request(const std::string& id, Json& out, std::string& err);   // headers, body sent and received

// recording of what the user does on the page
void record(bool on);
bool recording();
Json recorded();                                   // the steps since record(true)
}
