#include "core/settings.h"
#include "util/sys.h"
#include <cstdlib>
#include <set>

namespace {
struct Def { const char* key; const char* value; const char* help; };
const Def kDefs[] = {
    {"local_port", "8788", "port of the app's own window (this PC only)"},
    {"web", "off", "web access: off, local (this PC) or network"},
    {"web_port", "8443", "port of the web access"},
    {"web_tls", "on", "HTTPS on or off (always on for network; off is for a reverse proxy on this PC)"},
    {"web_host", "", "domain name a reverse proxy sends, only needed when web_tls is off"},
    {"tls_pfx", "", "your certificate (.pfx file); empty = a self-signed one"},
    {"tls_pfx_password", "", "password of that file"},
    {"anonymous", "on", "on or off: web visitors may chat without logging in"},
    {"anonymous_max_tokens", "8192", "longest answer for anonymous visitors"},
    {"anonymous_model", "", "model that answers anonymous visitors: empty = Inkling-2-Mini when it is there, same = yours, else a model file"},
    {"model", "", "model file in MODEL (empty = an installed Qwen4, else Inkling-2-Mini, else the first one)"},
    {"vision", "", "picture reader (.strata) in MODEL, empty = the one that matches the model"},
    {"context", "0", "context size in tokens, 0 = automatic"},
    {"context_max", "131072", "upper limit of the automatic context size"},
    {"character", "default", "who the assistant plays: an id from DATA\\personas"},
    {"speech_lang", "auto", "the language spoken to the microphone: auto, or two letters such as en"},
    {"char_names", "", "names given to characters: id=Name|id=Name"},
    {"char_aliases", "", "other words that call a character: id=word, word|id=word"},
    {"char_sound", "", "how a character sounds: id=speed,semitones|id=speed,semitones"},
    {"adult", "off", "18+ adult talk: on or off (this PC only; switched off by a children's character)"},
    {"no_russian", "on", "never answer in Russian, never read to the user in it, and hear Cyrillic speech as Ukrainian: on or off"},
    {"child_age", "6-9", "age group for children's characters: 2-5, 6-9 or 10-14"},
    {"reasoning", "auto", "auto, none, minimal, low, medium, high, xhigh or max"},
    {"browser", "ask", "browser actions: off, ask (each site once per chat) or on"},
    {"browser_schedules", "off", "on: saved scenarios may run by themselves on a timer"},
    {"browser_passwords", "off", "on: the assistant may type passwords, and recordings keep them as plain text"},
    {"browser_purchases", "off", "on: clicks that buy or pay are not asked first"},
    {"browser_deletes", "off", "on: clicks and requests that delete are not asked first"},
    {"agent_steps", "30", "most tool steps in one answer"},
    {"command_timeout", "600", "longest run time of one command, seconds"},
    {"search_url", "https://html.duckduckgo.com/html/?q=", "web search address, the search words are added at the end"},
    {"strata_mtp", "on", "Qwen4: draft tokens with the MTP file, on or off"},
    {"strata_spec", "0", "drafts per step, 0 = by the size of the pack"},
    {"strata_chunk", "0", "prompt tokens read at once, 0 = by the size of the pack: larger reads faster and leaves less of the model on the card"},
    {"strata_fast", "on", "STRATA's fast mode for NVIDIA cards (answers can differ very slightly), on or off"},
    {"strata_reserve", "512", "video memory STRATA leaves free, MiB"},
    {"strata_slots", "2", "Qwen4: conversations the engine keeps read at once (1 to 4); each takes some video memory"},
    {"api", "off", "the model for other programs on this PC (OpenAI-compatible, /v1), on or off"},
    {"api_key", "", "the key those programs send"},
    {"strata_args", "", "more options for the STRATA engine, separated by blanks (for tuning)"},
    {"image_tool", "bakery", "picture generator when both are ready: bakery (Krea 2), internal or ask"},
    {"image_internal", "on", "the built-in Stable Diffusion generator: on or off"},
    {"krea_backend", "", "Krea pictures: empty = Bakery's choice, Auto, Vulkan, CUDA or CPU"},
    {"krea_model", "", "Krea diffusion model file, empty = the one chosen in Bakery"},
    {"krea_lora", "", "Krea LoRA file, empty = none chosen here"},
    {"krea_lora_strength", "0.9", "strength of that LoRA"},
    {"krea_steps", "0", "Krea steps, 0 = Bakery's default"},
    {"krea_cfg", "0", "Krea guidance, 0 = Bakery's default"},
    {"krea_sampler", "", "ER-SDE or Euler, empty = Bakery's default"},
    {"krea_scheduler", "", "beta or simple, empty = Bakery's default"},
    {"image_backend", "auto", "built-in generator: auto, cuda, vulkan or cpu"},
    {"image_model", "", "image model file (empty = MODEL\\SD\\sd_xl_base_1.0.safetensors)"},
    {"image_vae", "", "VAE file (empty = MODEL\\SD\\sdxl_vae.safetensors when it is there)"},
    {"image_steps", "28", "steps of the built-in generator"},
    {"image_cfg", "6", "guidance of the built-in generator"},
    {"image_sampler", "dpm++2m", "sampling method"},
    {"image_scheduler", "karras", "noise schedule"},
    {"image_negative", "blurry, low quality, jpeg artifacts, deformed, distorted anatomy, extra limbs, extra fingers, messy, cluttered, abstract noise, watermark, signature, text", "what pictures should not contain"},
    {"image_enhance", "on", "let the chat model improve picture descriptions: on or off"},
    {"bakery_path", "", "DopplersBakery.exe, empty = not used"},
    {"anonymous_images", "1", "pictures one anonymous visit may make"},
    {"curtain_path", "", "d3c.exe of Doppler's 3D Curtain, empty = not used"},
    {"speaker", "Ryan", "voice for speech made by Bakery"},
    {"tray", "on", "closing and minimising the window hide the app in the tray: on or off"},
    {"tray_told", "no", "the app has explained once where it goes"},
};
std::string path() { return sys::join(sys::dataDir(), "settings.csv"); }
}

Settings& Settings::get() { static Settings s; return s; }

Settings::Settings() {
    for (auto& d : kDefs) v_[d.key] = d.value;
    std::string text;
    if (!sys::readFile(path(), text)) { save(); return; }
    std::set<std::string> seen;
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
        if (k != "key") { v_[k] = val; seen.insert(k); }
    }
    // up to 0.5.2 "ask" was the default: Bakery is the default now (a choice made afterwards is kept)
    if (!seen.count("image_internal") && v_["image_tool"] == "ask") v_["image_tool"] = "bakery";
    // a file from an older version gets the new settings written into it
    for (auto& d : kDefs) if (!seen.count(d.key)) { save(); break; }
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
