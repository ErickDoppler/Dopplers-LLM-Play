// The desktop window: a WebView2 view of the app's own web page.
#pragma once
#include <string>

int runWindow(const std::string& url, const std::string& origin);   // returns when the window is closed
// the Windows file dialog; kind: "folder", "model" or "certificate"; "" when cancelled
std::string pickPath(const std::string& kind);
void setDarkTitle(bool dark);
