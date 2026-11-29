// Reading the web for the agent. Nothing here runs without the user's permission (see agent.cpp).
#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace webget {

struct Page {
    int status = 0;
    std::string finalUrl, type, body;
    bool cut = false;                    // longer than the limit
};
// GET an http or https address, following redirects. false: could not be read (err is set).
bool get(const std::string& url, size_t maxBytes, const std::atomic<bool>& cancel, Page& out, std::string& err);
// GET into a file. progress(have, total): total is 0 when unknown.
bool save(const std::string& url, const std::string& file, const std::atomic<bool>& cancel,
          const std::function<void(unsigned long long, unsigned long long)>& progress, std::string& finalUrl, std::string& err);

struct Hit { std::string title, url, snippet; };
std::string searchUrl(const std::string& base, const std::string& query);
std::vector<Hit> parseResults(const std::string& html);      // DuckDuckGo's plain HTML result page
std::string htmlToText(const std::string& html);
std::string hostOf(const std::string& url);

}
