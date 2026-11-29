// The desktop window: a WebView2 view of the app's own web page.
#pragma once
#include <string>

int runWindow(const std::string& url, const std::string& origin);   // returns when the window is closed
std::string pickFolder();      // the Windows folder dialog, "" when cancelled
