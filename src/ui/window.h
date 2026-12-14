// The desktop window (a WebView2 view of the app's own web page) and the system tray icon.
// The taskbar shows the window while it is open; minimised or closed, the app lives in the tray only.
#pragma once
#include <functional>
#include <string>

struct AppStatus {
    int running = 0;                     // answers and jobs being made or waiting
    bool asking = false;                 // one of them waits for a permission or a choice
    bool failed = false;                 // the model could not start
    bool loaded = false;                 // the model is loaded or loading
    unsigned long finished = 0;          // counts the owner's finished answers
    std::string model;                   // its name, "" when none
    std::string webUrl;                  // address of the web access, "" when off
    unsigned long reports = 0;           // counts scheduled runs and tests that have something to say
    std::string report;                  // the newest of them
};
struct WindowHooks {
    std::function<AppStatus()> status;
    std::function<void(bool load)> model;      // load or unload the chat model
    std::function<bool()> trayOnClose;         // the setting: closing and minimising hide to the tray
    std::function<void(bool)> setTrayOnClose;
    std::function<bool()> firstHide;           // true once ever: explain where the app went
    std::string outputFolder;
    std::function<void()> closing;             // the window is going away: the app is on its way out
};

// returns when the user exits the app
int runWindow(const std::string& url, const std::string& origin, const WindowHooks& hooks, bool startHidden);
void showRunningWindow();                // asks an already running copy to come up
// the Windows file dialog; kind: "folder", "model", "image", "program" or "certificate"; "" when cancelled
std::string pickPath(const std::string& kind);
void setDarkTitle(bool dark);
