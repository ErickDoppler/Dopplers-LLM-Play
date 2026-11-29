#include "core/loras.h"
#include "util/sys.h"
#include <algorithm>
#include <cstdio>
#include <mutex>

namespace {
std::mutex g_mutex;
std::string csv() { return sys::join(sys::dataDir(), "loras.csv"); }

std::vector<Lora> readAll() {                           // g_mutex is held
    std::vector<std::string> files;
    sys::listFiles(loras::folder(), files, 3);
    std::vector<Lora> found;
    for (auto& f : files) {
        const std::string l = sys::lower(f);
        auto ends = [&](const char* e) { const size_t n = strlen(e); return l.size() > n && l.compare(l.size() - n, n, e) == 0; };
        // commas and colons would break the lists the engines take
        if (f.find_first_of(",:<>\"") != std::string::npos) continue;
        if (ends(".gguf") || ends(".safetensors") || ends(".ckpt") || ends(".pt")) { Lora x; x.file = f; x.chat = ends(".gguf"); found.push_back(x); }
    }
    std::sort(found.begin(), found.end(), [](const Lora& a, const Lora& b) { return sys::lower(a.file) < sys::lower(b.file); });
    std::vector<Lora> out;
    std::string text;
    sys::readFile(csv(), text);
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        const std::string line = sys::trim(text.substr(p, e - p));
        p = e + 1;
        const size_t a = line.find(','), b = a == std::string::npos ? a : line.find(',', a + 1);
        if (line.empty() || line[0] == '#' || b == std::string::npos) continue;
        const std::string name = line.substr(0, a);
        for (size_t i = 0; i < found.size(); i++) {
            if (sys::lower(found[i].file) != sys::lower(name)) continue;
            Lora x = found[i];
            x.enabled = sys::lower(sys::trim(line.substr(a + 1, b - a - 1))) == "yes";
            x.weight = atof(line.c_str() + b + 1);
            out.push_back(x);
            found.erase(found.begin() + i);
            break;
        }
    }
    out.insert(out.end(), found.begin(), found.end());
    return out;
}
bool store(const std::vector<Lora>& v) {
    std::string o = "# LoRA adapters of MODEL\\LORAs, applied from top to bottom.\r\n# file,enabled,weight\r\n";
    char w[32];
    for (auto& x : v) { snprintf(w, sizeof w, "%.2f", x.weight); o += x.file + "," + (x.enabled ? "yes" : "no") + "," + w + "\r\n"; }
    return sys::writeFile(csv(), o);
}
}  // namespace

namespace loras {
std::string folder() { return sys::join(sys::modelDir(), "LORAs"); }
std::vector<Lora> list() { std::lock_guard<std::mutex> g(g_mutex); return readAll(); }
bool change(const std::string& file, bool enabled, double weight, bool& chat) {
    std::lock_guard<std::mutex> g(g_mutex);
    auto v = readAll();
    for (auto& x : v) if (x.file == file) {
        x.enabled = enabled; x.weight = std::max(-4.0, std::min(4.0, weight)); chat = x.chat;
        return store(v);
    }
    return false;
}
bool move(const std::string& file, int step, bool& chat) {
    std::lock_guard<std::mutex> g(g_mutex);
    auto v = readAll();
    for (size_t i = 0; i < v.size(); i++) {
        if (v[i].file != file) continue;
        chat = v[i].chat;
        for (long long k = (long long)i + step; k >= 0 && k < (long long)v.size(); k += step)
            if (v[(size_t)k].chat == v[i].chat) { std::swap(v[i], v[(size_t)k]); return store(v); }
        return true;                                      // already first or last
    }
    return false;
}
std::vector<Lora> active(bool chat) {
    std::vector<Lora> out;
    for (auto& x : list()) if (x.chat == chat && x.enabled) out.push_back(x);
    return out;
}
}
