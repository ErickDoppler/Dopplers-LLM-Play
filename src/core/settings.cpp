#include "core/settings.h"
#include "util/sys.h"
#include <cstdlib>

namespace {
struct Def { const char* key; const char* value; const char* help; };
const Def kDefs[] = {
    {"port", "8788", "web server port"},
    {"backend", "auto", "auto, cuda, vulkan or cpu"},
    {"model", "", "model file in MODEL (empty = Inkling-2-Mini, else the first .gguf)"},
    {"mmproj", "", "vision file in MODEL (empty = the one that matches the model)"},
    {"context", "0", "context size in tokens, 0 = chosen from free memory"},
    {"context_max", "131072", "upper limit of the automatic context size"},
    {"threads", "0", "CPU threads, 0 = automatic"},
    {"parallel", "2", "chats answered at the same time"},
    {"reasoning", "auto", "auto, none, minimal, low, medium, high, xhigh or max"},
};
std::string path() { return sys::join(sys::dataDir(), "settings.csv"); }
}

Settings& Settings::get() { static Settings s; return s; }

Settings::Settings() {
    for (auto& d : kDefs) v_[d.key] = d.value;
    std::string text;
    if (!sys::readFile(path(), text)) { save(); return; }
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        std::string line = sys::trim(text.substr(p, e - p));
        p = e + 1;
        if (line.empty() || line[0] == '#') continue;
        size_t c = line.find(',');
        if (c == std::string::npos) continue;
        std::string k = sys::lower(sys::trim(line.substr(0, c))), val = sys::trim(line.substr(c + 1));
        if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
            std::string u;
            for (size_t i = 1; i + 1 < val.size(); i++) { u += val[i]; if (val[i] == '"' && val[i + 1] == '"') i++; }
            val = u;
        }
        if (k != "key") v_[k] = val;
    }
}

void Settings::save() {
    std::string o = "# Dopplers LLM Play settings. Restart the app after editing this file.\r\n";
    for (auto& d : kDefs) o += std::string("# ") + d.key + ": " + d.help + "\r\n";
    o += "key,value\r\n";
    for (auto& kv : v_) {
        std::string val = kv.second;
        if (val.find_first_of(",\"") != std::string::npos) {
            std::string q = "\"";
            for (char c : val) { q += c; if (c == '"') q += '"'; }
            val = q + "\"";
        }
        o += kv.first + "," + val + "\r\n";
    }
    sys::writeFile(path(), o);
}

std::string Settings::str(const std::string& key) { std::lock_guard<std::mutex> g(m_); return v_[key]; }
int Settings::num(const std::string& key) { return atoi(str(key).c_str()); }
void Settings::set(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> g(m_);
    std::string clean = value;
    for (char& c : clean) if (c == '\r' || c == '\n') c = ' ';
    v_[key] = clean;
    save();
}
