#include "web/server.h"
#include "core/schedule.h"
#include "core/characters.h"
#include "core/docs.h"
#include "core/voice.h"
#include "web/openai.h"
#include "core/webact.h"
#include "ui/browser.h"
#include "web/auth.h"
#include "web/tls.h"
#include "ui/window.h"
#include "version.h"
#include "core/agent.h"
#include "core/chats.h"
#include "core/download.h"
#include "core/engine.h"
#include "core/images.h"
#include "core/loras.h"
#include "core/media.h"
#include "core/settings.h"
#include "core/users.h"
#include "util/sys.h"
#include <ws2tcpip.h>
#include <shellapi.h>
#include <algorithm>
#include <set>

namespace {
const size_t kUserUpload = 40u * 1024 * 1024, kVisitorUpload = 10u * 1024 * 1024, kSmallBody = 4096, kTextBody = 1024 * 1024;

std::string urlDecode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16); i += 2;
        } else o += s[i];
    }
    return o;
}
std::string param(const std::string& query, const std::string& name) {
    size_t p = 0;
    while (p < query.size()) {
        size_t e = query.find('&', p);
        if (e == std::string::npos) e = query.size();
        std::string kv = query.substr(p, e - p);
        if (kv.rfind(name + "=", 0) == 0) return urlDecode(kv.substr(name.size() + 1));
        p = e + 1;
    }
    return "";
}
std::string cookieValue(const std::string& header, const std::string& name) {
    size_t p = 0;
    while (p < header.size()) {
        size_t e = header.find(';', p);
        if (e == std::string::npos) e = header.size();
        const std::string kv = sys::trim(header.substr(p, e - p));
        if (kv.rfind(name + "=", 0) == 0) return kv.substr(name.size() + 1);
        p = e + 1;
    }
    return "";
}

void reply(Stream& s, int code, const std::string& type, const std::string& body, const std::string& extra = "") {
    const char* text = code == 200 ? "OK" : code == 206 ? "Partial Content" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 403 ? "Forbidden"
                     : code == 413 ? "Payload Too Large" : code == 429 ? "Too Many Requests" : "Not Found";
    std::string h = "HTTP/1.1 " + std::to_string(code) + " " + text + "\r\nContent-Type: " + type +
                    "\r\nContent-Length: " + std::to_string(body.size()) +
                    "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
                    "X-Frame-Options: DENY\r\nContent-Security-Policy: default-src 'self'; script-src 'self' 'unsafe-inline' 'wasm-unsafe-eval'; "
                    "style-src 'self' 'unsafe-inline'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n"
                    "Connection: close\r\n" + extra + "\r\n";
    const std::string all = h + body;
    s.write(all.data(), all.size());
}
void json(Stream& s, const Json& j, int code = 200, const std::string& extra = "") { reply(s, code, "application/json; charset=utf-8", j.dump(), extra); }
void fail(Stream& s, const std::string& why, int code = 400) { Json j = Json::object(); j["error"] = why; json(s, j, code); }

// the Ukrainian voice: its files are a download in MODEL\liltts, the worker that runs them is part of the app
const char* const kTtsFiles[] = {"ort.wasm.min.js", "ort-wasm-simd-threaded.mjs", "ort-wasm-simd-threaded.wasm",
                                 "uk-frontend.js", "model.onnx", "stress.bin.gz"};
std::string ttsFile(const std::string& name) { return sys::join(sys::join(sys::modelDir(), "liltts"), name); }
bool ttsReady() {
    for (const char* f : kTtsFiles) if (!sys::exists(ttsFile(f))) return false;
    return true;
}
// the English voice (trained with trainer\, made by trainer\export_voice.py): in MODEL\liltts-en, run by the same ONNX Runtime
const char* const kEnFiles[] = {"model.onnx", "voice.json", "cmudict.dict.gz"};
std::string enFile(const std::string& name) { return sys::join(sys::join(sys::modelDir(), "liltts-en"), name); }
bool enReady() {
    for (int i = 0; i < 3; ++i) if (!sys::exists(ttsFile(kTtsFiles[i])) || !sys::exists(enFile(kEnFiles[i]))) return false;
    return true;
}
// the speech detector: its model, run by the same ONNX Runtime files as the voice
std::string vadFile() { return sys::join(sys::join(sys::modelDir(), "vad"), "silero_vad.onnx"); }
bool vadReady() {
    for (int i = 0; i < 3; ++i) if (!sys::exists(ttsFile(kTtsFiles[i]))) return false;
    return sys::exists(vadFile());
}
std::string mimeOf(const std::string& p) {
    const std::string l = sys::lower(p);
    auto ends = [&](const char* e) { size_t n = strlen(e); return l.size() >= n && l.compare(l.size() - n, n, e) == 0; };
    if (ends(".png")) return "image/png";
    if (ends(".jpg") || ends(".jpeg")) return "image/jpeg";
    if (ends(".gif")) return "image/gif";
    if (ends(".webp")) return "image/webp";
    if (ends(".bmp")) return "image/bmp";
    if (ends(".mp3")) return "audio/mpeg";
    if (ends(".wav")) return "audio/wav";
    if (ends(".mp4")) return "video/mp4";
    return "application/octet-stream";          // everything else is downloaded, never rendered
}

// "uploads/name" or "artifacts/name" inside the owner's folder, nothing else
bool safeUpload(const std::string& rel) {
    const size_t slash = rel.find('/');
    const std::string dir = rel.substr(0, slash);
    if (slash == std::string::npos || (dir != "uploads" && dir != "artifacts")) return false;
    const std::string n = rel.substr(slash + 1);
    return !n.empty() && n.find_first_of("/\\:*?\"<>|") == std::string::npos && n.find("..") == std::string::npos && n.back() != '.';
}
// keeps letters of any language, replaces characters Windows refuses
std::string safeName(const std::string& n) {
    std::string o;
    for (unsigned char c : n) o += (c < 32 || strchr("/\\:*?\"<>|", c)) ? '_' : (char)c;
    size_t k;
    while ((k = o.find("..")) != std::string::npos) o.replace(k, 2, "_");
    while (!o.empty() && (o.back() == '.' || o.back() == ' ')) o.pop_back();
    if (o.size() > 90) { size_t cut = o.size() - 90; while (cut < o.size() && (o[cut] & 0xC0) == 0x80) cut++; o = o.substr(cut); }
    return o.empty() ? "file" : o;
}
unsigned long long folderBytes(const std::string& dir) {
    std::vector<std::string> files;
    sys::listFiles(dir, files, 3);
    unsigned long long n = 0;
    for (auto& f : files) n += sys::fileSize(sys::join(dir, f));
    return n;
}

Json engineJson(bool desktop, bool visitor) {
    const EngineInfo i = Engine::get().info();
    Json en = Json::object();
    en["phase"] = i.phase; en["vision"] = i.vision; en["model"] = sys::fileName(i.model);
    // web visitors do not see folders, hardware or engine messages of this PC
    en["error"] = desktop || i.error.empty() ? i.error : std::string("the model could not start: ask the owner of this server");
    en["context"] = i.context;
    if (visitor) {                                          // they have a model of their own
        const std::string theirs = Engine::get().modelFor(true);
        if (theirs != i.model) { en["model"] = sys::fileName(theirs); en["vision"] = !theirs.empty() && !Engine::get().visionFor(theirs).empty(); en["context"] = 0; en["phase"] = theirs.empty() ? "failed" : "ready"; en["error"] = std::string(theirs.empty() ? "no model is available: ask the owner of this server" : ""); }
    }
    if (desktop) { en["backend"] = i.backend; en["device"] = i.device; en["parallel"] = i.parallel; en["loadSeconds"] = i.loadSeconds; }
    return en;
}

// the files the assistant made, newest first; only: just these (null: all of the owner's)
Json artifacts(const std::string& owner, const std::set<std::string>* only) {
    const std::string dir = sys::join(Chats::userDir(owner), "artifacts");
    std::vector<std::string> files;
    sys::listFiles(dir, files, 0);
    std::vector<std::pair<unsigned long long, std::string>> v;
    for (auto& f : files) {
        if (only && !only->count("artifacts/" + f)) continue;
        WIN32_FILE_ATTRIBUTE_DATA d;
        if (!GetFileAttributesExW(sys::widen(sys::join(dir, f)).c_str(), GetFileExInfoStandard, &d)) continue;
        v.push_back({((unsigned long long)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime, f});
    }
    std::sort(v.rbegin(), v.rend());
    Json out = Json::array();
    for (size_t i = 0; i < v.size() && i < 1000; i++) {
        Json o = Json::object(); o["path"] = "artifacts/" + v[i].second; o["name"] = v[i].second;
        o["size"] = sys::humanSize(sys::fileSize(sys::join(dir, v[i].second))); out.push(o);
    }
    return out;
}

// the picture generators a picture can be made again with
Json painters(bool desktop) {
    Json out = Json::array();
    auto add = [&](const char* tool, const std::string& model, const std::string& label) {
        Json o = Json::object(); o["tool"] = tool; o["model"] = model; o["label"] = label; out.push(o);
    };
    (void)desktop;
    if (images::internalReady()) {
        add("internal", "", images::toolLabel("internal"));
        for (auto& m : images::models())
            if (sys::lower(sys::fileName(m)) != sys::lower(sys::fileName(images::modelFile()))) add("internal", m, "Built-in (" + sys::fileName(m) + ")");
    }
    if (images::bakeryReady()) add("bakery", "", images::toolLabel("bakery"));
    return out;
}

Json setupJson() {
    Engine& e = Engine::get();
    Settings& st = Settings::get();
    Json setup = Json::object();
    Json packs = Json::array();
    for (auto& p : catalog()) {
        const bool inst = packInstalled(p);
        bool usable = inst;                  // a model is not ready without what it needs
        for (auto& n : p.needs) for (auto& q : catalog()) if (q.id == n && !packInstalled(q)) usable = false;
        Json o = Json::object();
        o["id"] = p.id; o["label"] = p.label; o["note"] = p.note; o["size"] = sys::humanSize(p.bytes());
        unsigned long long left = inst ? 0 : p.bytes();       // still to download
        if (!inst && !p.zip)
            for (auto& f : p.files) if (sys::fileSize(sys::join(sys::modelDir(), f.name)) == f.size) left -= f.size;
        o["bytes"] = (double)left;
        Json needs = Json::array();
        for (auto& n : p.needs) needs.push(n);
        o["needs"] = needs;
        o["installed"] = usable; o["card"] = (double)p.card;
        packs.push(o);
    }
    setup["packs"] = packs;
    const std::string chosen = e.chosenModel();          // ready: there is a model and the engine it runs on
    setup["ready"] = !chosen.empty() && !Engine::engineExe(Engine::family(chosen)).empty() && cudaDriverMajor() >= 1200;
    const DownloadState d = Downloader::get().state();
    Json dl = Json::object();
    dl["running"] = d.running; dl["failed"] = d.failed; dl["done"] = d.done; dl["phase"] = d.phase; dl["file"] = d.file;
    dl["error"] = d.error; dl["have"] = (double)d.have; dl["total"] = (double)d.total; dl["speed"] = d.bytesPerSecond;
    setup["download"] = dl;
    Json models = Json::array();
    for (auto& m : e.models()) models.push(m);
    setup["models"] = models; setup["model"] = e.chosenModel();
    Json devs = Json::array();
    for (auto& x : e.devices()) {
        Json o = Json::object(); o["id"] = x.id; o["name"] = x.name; o["mb"] = (double)x.totalMiB; devs.push(o);
    }
    setup["devices"] = devs;
    setup["noGpu"] = cudaDriverMajor() < 1200;
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    setup["ramGB"] = ms.ullTotalPhys / 1073741824.0; setup["freeGB"] = ms.ullAvailPhys / 1073741824.0;
    ULARGE_INTEGER disk = {};
    GetDiskFreeSpaceExW(sys::widen(sys::exeDir()).c_str(), &disk, nullptr, nullptr);
    setup["diskFreeGB"] = disk.QuadPart / 1073741824.0;
    Json set = Json::object();
    for (const char* k : {"reasoning", "web", "web_tls", "web_host", "tls_pfx", "anonymous", "anonymous_model", "model", "vision", "search_url"}) set[k] = st.str(k);
    for (const char* k : {"context", "context_max", "agent_steps", "command_timeout", "web_port", "anonymous_max_tokens"}) set[k] = st.num(k);
    set["speech_lang"] = st.str("speech_lang"); set["no_russian"] = st.str("no_russian"); set["character"] = st.str("character"); set["child_age"] = st.str("child_age"); set["adult"] = st.str("adult");
    set["api"] = st.str("api"); set["api_key"] = st.str("api_key"); set["api_url"] = WebServer::get().origin() + "/v1";
    set["has_pfx_password"] = !st.str("tls_pfx_password").empty();
    setup["settings"] = set;
    const TestState t = e.testState();
    Json test = Json::object();
    test["running"] = t.running; test["ok"] = t.ok; test["stage"] = t.stage; test["result"] = sys::toUtf8(t.result); test["path"] = t.path;
    setup["test"] = test;
    Json list = Json::array();
    for (auto& u : users::load(sys::join(sys::dataDir(), "users.csv"))) { Json o = Json::object(); o["name"] = u.name; o["enabled"] = u.enabled; list.push(o); }
    setup["users"] = list;
    Json iset = Json::object();
    for (const char* k : {"image_tool", "image_internal", "krea_backend", "krea_model", "krea_lora", "krea_lora_strength", "krea_steps", "krea_cfg", "krea_sampler", "krea_scheduler", "image_backend", "image_model", "image_vae", "image_cfg", "image_sampler", "image_scheduler", "image_negative", "image_enhance", "bakery_path"}) setup["settings"][k] = st.str(k);
    for (const char* k : {"image_steps", "anonymous_images"}) setup["settings"][k] = st.num(k);
    std::string why;
    iset["ready"] = images::internalReady(&why); iset["why"] = why; iset["bakery"] = images::bakeryReady();
    const images::Test it = images::testState();
    iset["testRunning"] = it.running; iset["testOk"] = it.ok; iset["testStage"] = it.stage; iset["testResult"] = sys::toUtf8(it.result);
    setup["images"] = iset;
    for (const char* k : {"curtain_path", "speaker"}) setup["settings"][k] = st.str(k);
    setup["settings"]["tray"] = st.str("tray");
    for (const char* k : {"browser", "browser_passwords", "browser_purchases", "browser_deletes", "browser_schedules"}) setup["settings"][k] = st.str(k);
    setup["version"] = PLAY_VERSION;
    const media::Features f = media::features();
    Json md = Json::object();
    md["bakery"] = sys::toUtf8(f.bakeryNote); md["curtain"] = sys::toUtf8(f.curtainNote);
    setup["media"] = md;
    Json lr = Json::array();
    for (auto& l : loras::list()) { Json o = Json::object(); o["file"] = sys::toUtf8(l.file); o["enabled"] = l.enabled; o["weight"] = l.weight; lr.push(o); }
    setup["loras"] = lr;
    setup["tools"] = agent::allowedToolsJson();
    return setup;
}
}  // namespace

WebServer& WebServer::get() { static WebServer w; return w; }
std::string WebServer::origin() const { return "http://127.0.0.1:" + std::to_string(desktop_.port); }
std::string WebServer::url() const { return origin() + "/?key=" + key_; }
std::string WebServer::webAddress() {
    std::lock_guard<std::mutex> g(webMutex_);
    if (!web_.running) return "";
    return std::string(web_.tls ? "https" : "http") + "://localhost:" + std::to_string(web_.port) + "/";
}

Json WebServer::webInfo() {
    std::lock_guard<std::mutex> g(webMutex_);
    Json w = Json::object();
    w["running"] = web_.running.load(); w["error"] = webError_;
    Json urls = Json::array();
    if (web_.running) {
        const std::string scheme = web_.tls ? "https://" : "http://", port = ":" + std::to_string(web_.port) + "/";
        urls.push(scheme + "localhost" + port);
        if (Settings::get().str("web") == "network") {
            char host[256] = ""; gethostname(host, sizeof host - 1);
            addrinfo hints = {}, *res = nullptr; hints.ai_family = AF_INET;
            if (getaddrinfo(host, nullptr, &hints, &res) == 0) {
                for (addrinfo* a = res; a; a = a->ai_next) {
                    char ip[64] = "";
                    inet_ntop(AF_INET, &((sockaddr_in*)a->ai_addr)->sin_addr, ip, sizeof ip);
                    urls.push(scheme + ip + port);
                }
                freeaddrinfo(res);
            }
        }
    }
    w["urls"] = urls;
    w["fingerprint"] = web_.running && web_.tls ? web_.tls->fingerprint() : std::string();
    w["users"] = (int)users::load(sys::join(sys::dataDir(), "users.csv")).size();
    return w;
}

void WebServer::handle(unsigned long long sk, std::string address, bool web, int port, bool hostCheck, std::shared_ptr<TlsContext> tls) {
    SOCKET sock = (SOCKET)sk;
    DWORD to = 20000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&to, sizeof to);
    Stream s(sock);
    const double started = sys::now();
    if (tls && !s.handshake(*tls, started + 15)) return;

    // ---------------- request head
    Req r;
    r.address = address;
    std::string buf; char tmp[16384];
    size_t hend;
    while ((hend = buf.find("\r\n\r\n")) == std::string::npos) {
        if (buf.size() > 16384 || sys::now() - started > 20) return;
        int k = s.read(tmp, sizeof tmp);
        if (k <= 0) return;
        buf.append(tmp, k);
    }
    {
        const size_t le = buf.find("\r\n");
        const std::string first = buf.substr(0, le);
        const size_t a = first.find(' '), b = first.rfind(' ');
        if (a == std::string::npos || b <= a) return;
        r.method = first.substr(0, a);
        const std::string target = first.substr(a + 1, b - a - 1);
        const size_t q = target.find('?');
        r.path = urlDecode(target.substr(0, q));
        if (q != std::string::npos) r.query = target.substr(q + 1);
        for (size_t pos = le + 2; pos < hend;) {
            const size_t nx = buf.find("\r\n", pos);
            const std::string line = buf.substr(pos, nx - pos);
            const size_t c = line.find(':');
            if (c != std::string::npos) r.h[sys::lower(sys::trim(line.substr(0, c)))] = sys::trim(line.substr(c + 1));
            pos = nx + 2;
        }
    }

    // ---------------- who is asking
    Settings& st = Settings::get();
    Auth& auth = Auth::get();
    const std::string p = std::to_string(port);
    const std::string cookieName = (web ? "dlps" : "dlpk") + p;
    const std::string cookie = cookieValue(r.h["cookie"], cookieName);
    if (hostCheck) {                                        // DNS-rebinding guard
        std::string host = sys::lower(r.h["host"]);
        const std::string allowed = sys::lower(st.str("web_host"));
        const bool local = host == "127.0.0.1:" + p || host == "localhost:" + p;
        if (!local && !(web && !allowed.empty() && (host == allowed || host == allowed + ":" + p))) { reply(s, 403, "text/plain", "forbidden"); return; }
    }

    // ---------------- other programs on this PC, with the key from Settings
    if (r.path.rfind("/v1/", 0) == 0) {
        const std::string key = st.str("api_key");
        if (web || st.str("api") != "on") openai::refuse(s, 404, "the local API is off");
        else if (key.empty() || r.h["authorization"] != "Bearer " + key) openai::refuse(s, 401, "the key is missing or wrong (Settings > Local API)");
        else {
            const size_t want = r.h.count("content-length") ? (size_t)strtoull(r.h["content-length"].c_str(), nullptr, 10) : 0;
            if (want > 12u * 1024 * 1024) openai::refuse(s, 413, "the request is too large");
            else {
                if (sys::lower(r.h["expect"]) == "100-continue") s.write("HTTP/1.1 100 Continue\r\n\r\n", 25);
                r.body = buf.substr(hend + 4);
                const double until = sys::now() + 60;
                while (r.body.size() < want) {
                    const int k = s.read(tmp, sizeof tmp);
                    if (k <= 0 || sys::now() > until) return;
                    r.body.append(tmp, k);
                }
                r.body.resize(want);
                openai::answer(s, r.method, r.path, r.body);
            }
        }
        s.close();
        return;
    }

    std::string owner;                                      // chats and files belong to this
    bool desktop = false, member = false, guest = false;
    if (!web) {
        if (r.method == "GET" && r.path == "/" && param(r.query, "key") == key_) {
            // store the key in a cookie and take it out of the address
            reply(s, 200, "text/html; charset=utf-8", "<!doctype html><meta http-equiv=\"refresh\" content=\"0;url=/\">",
                  "Set-Cookie: " + cookieName + "=" + key_ + "; Path=/; HttpOnly; SameSite=Strict\r\n");
            return;
        }
        if (cookie != key_) { reply(s, 401, "text/plain; charset=utf-8", "Open the address shown by Dopplers LLM Play (it contains ?key=...)."); return; }
        desktop = true;
        std::lock_guard<std::mutex> g(stateMutex_);
        owner = desktopUser_;
        member = owner != "default";
    } else {
        const std::string user = cookie.empty() ? "" : auth.sessionUser(cookie);
        if (!user.empty()) { owner = user; member = true; }
        else if (st.str("anonymous") != "off") {
            std::string t = r.h["x-anon"];
            if (t.empty()) t = param(r.query, "a");         // pictures cannot send headers
            if (!t.empty() && auth.visitor(t)) { owner = "~" + t; guest = true; }
        }
    }

    // ---------------- request body, size limited by who sends it
    const size_t want = r.h.count("content-length") ? (size_t)strtoull(r.h["content-length"].c_str(), nullptr, 10) : 0;
    if (r.method == "POST" && r.h["x-play"] != "1") { reply(s, 403, "text/plain", "forbidden"); return; }
    const size_t limit = r.path == "/api/voice" ? (desktop || member ? 12u * 1024 * 1024 : 0)   // six minutes of speech
                       : r.path == "/api/upload" ? (guest ? kVisitorUpload : (desktop || member ? kUserUpload : 0))
                       : (desktop || member || guest ? kTextBody : kSmallBody);
    if (want > limit) { fail(s, limit ? "too large" : "please log in", limit ? 413 : 401); return; }
    r.body = buf.substr(hend + 4);
    const double bodyDeadline = sys::now() + 180;
    while (r.body.size() < want) {
        int k = s.read(tmp, sizeof tmp);
        if (k <= 0 || sys::now() > bodyDeadline) return;
        r.body.append(tmp, k);
    }
    r.body.resize(want);

    // ---------------- open to everybody
    if (r.method == "GET" && (r.path == "/favicon.png" || r.path == "/favicon.ico")) {
        HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(102), (LPCWSTR)RT_RCDATA);
        HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
        if (!mem) { reply(s, 404, "text/plain", "not found"); return; }
        reply(s, 200, "image/png", std::string((const char*)LockResource(mem), SizeofResource(nullptr, res)));
        return;
    }
    if (r.method == "GET" && r.path.rfind("/tts/", 0) == 0) {
        const std::string name = r.path.substr(5);
        const std::string type = name.size() > 5 && name.compare(name.size() - 5, 5, ".wasm") == 0 ? "application/wasm"
                               : name.find("js") != std::string::npos && name.find(".gz") == std::string::npos ? "text/javascript; charset=utf-8"
                               : "application/octet-stream";
        if (name == "worker.js") {
            HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(103), (LPCWSTR)RT_RCDATA);
            HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
            if (mem) { reply(s, 200, type, std::string((const char*)LockResource(mem), SizeofResource(nullptr, res))); return; }
        }
        std::string data;
        if (name == "en-frontend.js") {
            HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(105), (LPCWSTR)RT_RCDATA);
            HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
            if (mem) { reply(s, 200, "text/javascript; charset=utf-8", std::string((const char*)LockResource(mem), SizeofResource(nullptr, res))); return; }
        }
        for (const char* f : kEnFiles)
            if (name == std::string("en/") + f && sys::readFile(enFile(f), data)) { reply(s, 200, type, data); return; }
        if (name == "vad.js") {
            HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(104), (LPCWSTR)RT_RCDATA);
            HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
            if (mem) { reply(s, 200, "text/javascript; charset=utf-8", std::string((const char*)LockResource(mem), SizeofResource(nullptr, res))); return; }
        }
        if (name == "silero_vad.onnx" && sys::readFile(vadFile(), data)) { reply(s, 200, type, data); return; }
        for (const char* f : kTtsFiles)                     // only these names, nothing built from what was asked for
            if (name == f && sys::readFile(ttsFile(f), data)) { reply(s, 200, type, data); return; }
        reply(s, 404, "text/plain", "not found"); return;
    }
    if (r.method == "GET" && r.path == "/") {
        HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(101), (LPCWSTR)RT_RCDATA);
        HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
        if (!mem) { reply(s, 404, "text/plain", "page missing"); return; }
        reply(s, 200, "text/html; charset=utf-8", std::string((const char*)LockResource(mem), SizeofResource(nullptr, res)));
        return;
    }
    bool ok = true; const Json b = r.path == "/api/upload" || r.path == "/api/voice" ? Json() : Json::parse(r.body.empty() ? "{}" : r.body, &ok);
    if (!ok) { fail(s, "bad request"); return; }
    Json done = Json::object(); done["ok"] = true;
    const std::string secure = tls ? "; Secure" : "";

    if (r.method == "GET" && r.path == "/api/challenge") {
        const std::string c = auth.challenge(r.address);
        if (c.empty()) { fail(s, "too many attempts: wait a minute", 429); return; }
        Json j = Json::object(); j["code"] = c; json(s, j); return;
    }
    if (r.method == "POST" && r.path == "/api/login") {
        std::string why;
        if (desktop) {
            std::string name = b.str("user");
            if (!auth.check(r.address, name, b.str("code"), b.str("reply"), why)) { fail(s, why, 401); return; }
            { std::lock_guard<std::mutex> g(stateMutex_); desktopUser_ = name; }
            json(s, done); return;
        }
        const std::string token = auth.login(r.address, b.str("user"), b.str("code"), b.str("reply"), why);
        if (token.empty()) { fail(s, why, 401); return; }
        json(s, done, 200, "Set-Cookie: " + cookieName + "=" + token + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=604800" + secure + "\r\n");
        return;
    }
    if (r.method == "POST" && r.path == "/api/logout") {
        if (desktop) { std::lock_guard<std::mutex> g(stateMutex_); desktopUser_ = "default"; json(s, done); return; }
        auth.logout(cookie);
        json(s, done, 200, "Set-Cookie: " + cookieName + "=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0" + secure + "\r\n");
        return;
    }
    if (web && r.method == "POST" && r.path == "/api/anon") {
        if (st.str("anonymous") == "off") { fail(s, "please log in", 401); return; }
        const std::string t = auth.newVisitor(r.address);
        if (t.empty()) { fail(s, "too many anonymous visitors: log in or try later", 429); return; }
        Json j = Json::object(); j["token"] = t; j["chat"] = Chats::get().create("~" + t); json(s, j); return;
    }

    if (web && r.method == "POST" && r.path == "/api/bye") {   // also right after logging in, when the cookie already names a user
        const std::string t = r.h["x-anon"];
        if (!t.empty() && auth.visitor(t)) { auth.dropVisitor(t); Chats::get().drop("~" + t); }
        json(s, done); return;
    }

    // ---------------- everything below needs an identity
    if (owner.empty()) {
        if (r.method == "GET" && r.path == "/api/state") {
            Json j = Json::object(), me = Json::object();
            me["kind"] = "nobody"; me["anonymous"] = st.str("anonymous") != "off"; j["me"] = me;
            json(s, j); return;
        }
        fail(s, "please log in", 401); return;
    }
    Chats& chats = Chats::get();
    std::string err;

    if (r.method == "GET" && r.path == "/api/state") {
        const std::string chat = param(r.query, "chat");
        const long long rev = atoll(param(r.query, "rev").c_str());
        Json j = Json::object(), me = Json::object();
        me["kind"] = guest ? "guest" : member ? "user" : "owner";
        me["name"] = guest ? std::string("anonymous") : owner;
        me["desktop"] = desktop; me["anonymous"] = st.str("anonymous") != "off";
        j["me"] = me;
        if (!guest) j["voice"] = voice::ready();
        if (desktop) { j["tts"] = ttsReady(); j["tts_en"] = enReady(); j["vad"] = vadReady(); }
        j["engine"] = engineJson(desktop, guest);
        if (desktop) { j["setup"] = setupJson(); j["web"] = webInfo(); }
        if (desktop && browser::available() && Settings::get().str("browser") != "off") j["browser"] = browser::state();
        if (desktop) {
            const characters::Character c = characters::current();
            Json o = Json::object(); o["id"] = c.id; o["name"] = sys::toUtf8(c.name); o["child"] = c.child;
            o["called"] = sys::toUtf8(characters::wakeName(c));
            o["aliases"] = sys::toUtf8(characters::aliases(c.id));
            o["voice"] = sys::toUtf8(c.get("voice"));
            const characters::Sound how = characters::sound(c);
            o["speed"] = how.speed; o["pitch"] = how.pitch;
            o["adult"] = !c.child && Settings::get().str("adult") == "on";
            j["character"] = o;
        }
        if (desktop) j["schedules"] = schedule::list(owner);
        if (!guest) { j["chats"] = chats.list(owner); j["groups"] = chats.groups(owner); }
        j["painters"] = painters(desktop);
        j["tasks"] = chats.tasks(owner, desktop);
        j["finished"] = chats.history(owner);
        if (param(r.query, "all") == "1") j["artifacts"] = artifacts(owner, nullptr);
        else { const std::set<std::string> mine = chats.artifactsOf(owner, chat); j["artifacts"] = artifacts(owner, &mine); }
        if (!chat.empty()) {
            const long long now = chats.rev(owner, chat);
            if (now && now != rev) j["chat"] = chats.view(owner, chat, desktop);
            j["chatGone"] = now == 0;
        }
        json(s, j); return;
    }
    if (r.method == "GET" && r.path.rfind("/file/", 0) == 0) {
        const std::string rel = r.path.substr(6);
        std::string data;
        if (!safeUpload(rel) || !sys::readFile(sys::join(Chats::userDir(owner), rel), data)) { reply(s, 404, "text/plain", "not found"); return; }
        const std::string mime = mimeOf(rel);
        // uploaded pictures show in place; what the assistant made is offered as a download (the page still shows and plays it)
        const bool inPlace = mime.rfind("image/", 0) == 0 && rel.rfind("uploads/", 0) == 0;
        std::string extra = inPlace ? "" : "Content-Disposition: attachment\r\n";
        int status = 200;
        const std::string range = r.h["range"];              // players ask for parts to jump in a file
        if (range.rfind("bytes=", 0) == 0 && !data.empty()) {
            const size_t dash = range.find('-');
            unsigned long long from = strtoull(range.c_str() + 6, nullptr, 10), to = data.size() - 1;
            if (dash == 6) { const unsigned long long n = strtoull(range.c_str() + 7, nullptr, 10); from = n < data.size() ? data.size() - n : 0; }
            else if (dash != std::string::npos && dash + 1 < range.size()) to = std::min<unsigned long long>(to, strtoull(range.c_str() + dash + 1, nullptr, 10));
            if (from <= to && from < data.size()) {
                extra += "Content-Range: bytes " + std::to_string(from) + "-" + std::to_string(to) + "/" + std::to_string(data.size()) + "\r\n";
                data = data.substr((size_t)from, (size_t)(to - from + 1));
                status = 206;
            }
        }
        reply(s, status, mime, data, extra + "Accept-Ranges: bytes\r\n");
        return;
    }
    if (r.method != "POST") { reply(s, 404, "text/plain", "not found"); return; }

    if (r.path == "/api/upload") {
        const std::string rel = "uploads/" + sys::timestamp() + "-" + sys::randomHex(2) + "-" + safeName(param(r.query, "name"));
        if (guest && folderBytes(sys::join(sys::outputDir(), "anonymous")) + r.body.size() > 300ull * 1024 * 1024) { fail(s, "the space for anonymous files is full", 429); return; }
        if (!safeUpload(rel) || !sys::writeFile(sys::join(Chats::userDir(owner), rel), r.body)) { fail(s, "cannot save the file"); return; }
        Json j = Json::object(); j["path"] = rel; json(s, j); return;
    }
    if (r.path == "/api/voice") {                           // speech to text; the page puts it into the message box
        if (guest) { fail(s, "log in to use voice input", 403); return; }
        std::string text;
        const std::string warm = param(r.query, "warm");       // hands-free switched on (1) or off (0)
        if (!warm.empty()) { if (warm == "1" || desktop) voice::keep(warm == "1"); json(s, Json::object()); return; }
        const bool listening = param(r.query, "live") == "1";
        std::string hint;
        if (listening && desktop) {
            const characters::Character c = characters::current();
            const std::string more = characters::aliases(c.id);
            hint = characters::wakeName(c) + (more.empty() ? "" : ", also called " + more);
        }
        if (!voice::transcribe(r.body, text, err, hint, listening)) { fail(s, err); return; }
        Json j = Json::object(); j["text"] = text; json(s, j); return;
    }
    if (r.path == "/api/send") {
        std::vector<std::string> files;
        for (auto& f : b.get("files").a) if (safeUpload(f.asStr()) && files.size() < 12) files.push_back(f.asStr());
        std::string effort;
        for (const char* a : {"none", "minimal", "low", "medium", "high", "xhigh", "max"}) if (b.str("reasoning") == a) effort = a;
        if (!chats.send(owner, b.str("chat"), b.str("text"), files, effort, desktop, err, b.boolean("voice", false))) fail(s, err); else json(s, done);
        return;
    }
    if (r.path == "/api/stop") { chats.stop(owner, b.str("chat")); json(s, done); return; }
    if (r.path == "/api/compress") { if (!chats.compress(owner, b.str("chat"), err)) fail(s, err); else json(s, done); return; }
    if (r.path == "/api/answer") {      // permissions: the PC only; choices (open questions): also the chat's web user
        if (!chats.answer(owner, b.str("chat"), b.integer("id", 0), b.str("choice"), b.str("value"), desktop)) fail(s, "this question cannot be answered here or is closed");
        else json(s, done);
        return;
    }
    if (r.path == "/api/image/redo") {
        if (desktop && characters::current().child) { fail(s, "pictures from your own words are off while a children's character is chosen"); return; }
        if (!chats.redo(owner, b.str("chat"), b.integer("message", -1), b.integer("part", -1), b.str("tool"), b.str("model"), desktop, err)) fail(s, err);
        else json(s, done);
        return;
    }
    if (r.path == "/api/tasks") {                           // the list of finished tasks
        std::vector<std::string> ids;
        for (auto& x : b.get("ids").a) ids.push_back(x.asStr());
        const std::string action = b.str("action");
        if (action != "remove" && action != "clear") { fail(s, "unknown action"); return; }
        chats.forget(owner, ids, action == "clear"); json(s, done); return;
    }
    if (r.path == "/api/artifacts") {                       // every owner manages their own files
        std::vector<std::string> paths;
        for (auto& x : b.get("paths").a) paths.push_back(x.asStr());
        const std::string action = b.str("action");
        bool good = false;
        if (action == "delete") good = chats.removeArtifacts(owner, paths, err);
        else if (action == "rename" && paths.size() == 1) good = chats.renameArtifact(owner, paths[0], b.str("name"), err);
        else if (action == "copy" && desktop) {             // into a folder of this PC: the owner's window only
            const int n = chats.copyArtifacts(owner, paths, b.str("folder"), err);
            good = n >= 0; done["copied"] = n;
        } else err = "unknown action";
        if (good) json(s, done); else fail(s, err);
        return;
    }
    if (guest) {
        fail(s, "please log in", 401); return;
    }
    if (r.path == "/api/find") { done["found"] = chats.search(owner, b.str("text").substr(0, 200)); json(s, done); return; }
    if (r.path == "/api/new") { done["id"] = chats.create(owner, b.str("group"), b.boolean("fresh", false)); json(s, done); return; }
    if (r.path == "/api/chat") {
        const std::string action = b.str("action"), id = b.str("id");
        bool good = false;
        if (action == "rename") good = chats.rename(owner, id, b.str("title"), err);
        else if (action == "move") good = chats.move(owner, id, b.str("group"), err);
        else if (action == "delete") good = chats.erase(owner, id, err);
        else if (action == "fork") {
            std::vector<int> picks;
            for (auto& x : b.get("picks").a) picks.push_back(x.integer(-1));
            const std::string n = chats.fork(owner, id, b.integer("upto", -1), err, picks);
            good = !n.empty(); done["id"] = n;
        }
        else err = "unknown action";
        if (good) json(s, done); else fail(s, err);
        return;
    }
    if (r.path == "/api/group") {
        if (!chats.group(owner, b.str("action"), b.str("name"), b.str("to"), err)) fail(s, err); else json(s, done);
        return;
    }
    if (!desktop) { fail(s, "only the owner of this PC can do that", 403); return; }

    // ---------------- control of the PC: the desktop window only
    if (r.path == "/api/project") {
        if (!chats.setProject(owner, b.str("chat"), b.str("path"), err)) fail(s, err); else json(s, done);
        return;
    }
    if (r.path == "/api/browse") { done["path"] = pickPath(b.str("kind", "folder")); json(s, done); return; }
    if (r.path == "/api/document") {                        // the text of a document, for the reading panel
        const std::string rel = b.str("path");
        std::string full;
        if (safeUpload(rel)) full = sys::join(Chats::userDir(owner), rel);
        else if (desktop) full = agent::projectFile(chats.view(owner, b.str("chat"), true).str("project"), rel);
        std::vector<docs::Part> parts;
        std::string title;
        if (full.empty() || !sys::exists(full)) { fail(s, "the file is gone"); return; }
        if (!docs::textOf(full, parts, err, &title)) { fail(s, err); return; }
        Json list = Json::array();
        size_t total = 0;
        bool cut = false;
        for (auto& p : parts) {
            if (total > 3u * 1024 * 1024) { cut = true; break; }
            Json o = Json::object(); o["place"] = p.place; o["text"] = sys::toUtf8(p.text);
            total += p.text.size();
            list.push(o);
        }
        done["title"] = title; done["parts"] = list; done["cut"] = cut;
        json(s, done); return;
    }
    if (r.path == "/api/reveal") {                          // shows a file in Explorer, never opens or runs it
        const std::string rel = b.str("path");
        std::string full = sys::join(Chats::userDir(owner), rel);
        if (!safeUpload(rel) || !sys::exists(full)) { fail(s, "the file is gone"); return; }
        wchar_t windir[MAX_PATH]; GetWindowsDirectoryW(windir, MAX_PATH);
        const std::wstring args = L"/select,\"" + sys::widen(full) + L"\"";
        ShellExecuteW(nullptr, L"open", (std::wstring(windir) + L"\\explorer.exe").c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
        json(s, done); return;
    }
    if (r.path == "/api/download") {
        std::vector<std::string> ids;
        for (auto& x : b.get("ids").a) ids.push_back(x.asStr());
        if (!Downloader::get().start(ids, err)) fail(s, err); else json(s, done);
        return;
    }
    if (r.path == "/api/download/cancel") { Downloader::get().cancel(); json(s, done); return; }
    if (r.path == "/api/engine") {
        if (b.str("action") == "stop") Engine::get().stop(); else Engine::get().start();
        json(s, done); return;
    }
    if (r.path == "/api/browser") {                         // the browser panel of the app's window
        const std::string action = b.str("action");
        if (!browser::available() || Settings::get().str("browser") == "off") { fail(s, "browser actions are switched off (Settings > Allowed tools)"); return; }
        if (action == "place") {
            const double k = std::max(0.5, std::min(5.0, b.num("scale", 1.0)));
            browser::place((int)(b.num("x", 0) * k), (int)(b.num("y", 0) * k), (int)(b.num("w", 0) * k), (int)(b.num("h", 0) * k), b.boolean("visible", false));
        } else if (action == "open" || action == "tab_new") {
            if (!browser::open(sys::trim(b.str("url")), action == "tab_new", err)) { fail(s, err); return; }
        } else if (action == "tab_select") browser::selectTab(b.integer("tab", 0));
        else if (action == "tab_close") browser::closeTab(b.integer("tab", 0));
        else if (action == "back" || action == "forward" || action == "reload") browser::history(action);
        else if (action == "record_start") {
            if (webact::running()) { fail(s, "a scenario is running by itself: wait until it is done"); return; }
            webact::startRecording();
        }
        else if (action == "record_stop") {
            const std::string rel = webact::stopRecording(owner, sys::trim(b.str("name")), err);
            if (rel.empty()) { fail(s, err); return; }
            chats.addMade(owner, b.str("chat"), rel);
            done["path"] = rel;
        } else { fail(s, "unknown action"); return; }
        json(s, done); return;
    }
    if (r.path == "/api/schedule") {                        // scenarios that run by themselves, and test reports
        const std::string action = b.str("action"), name = sys::trim(b.str("name")), id = b.str("id");
        if (action == "inspect") {
            const webact::Plan p = webact::plan(owner, name);
            if (!p.ok) { fail(s, p.why); return; }
            done["text"] = webact::summary(p);
        } else if (action == "add") {
            if (!schedule::add(owner, name, b.str("when"), err)) { fail(s, err); return; }
        } else if (action == "test") {
            if (!schedule::test(owner, name, b.str("chat"), err)) { fail(s, err); return; }
        } else if (action == "run") {
            if (!schedule::runNow(owner, id, err)) { fail(s, err); return; }
        } else if (action == "remove") schedule::remove(owner, id);
        else { fail(s, "unknown action"); return; }
        json(s, done); return;
    }
    if (r.path == "/api/theme") { setDarkTitle(b.boolean("dark", true)); json(s, done); return; }
    if (r.path == "/api/model/test") {
        if (chats.anyBusy()) { fail(s, "wait until the running answers are finished"); return; }
        if (!Engine::get().startTest(sys::trim(b.str("model")), sys::trim(b.str("vision")), err)) fail(s, err); else json(s, done);
        return;
    }
    if (r.path == "/api/model/use") {                       // switches to another model file and loads it
        const std::string model = sys::trim(b.str("model"));
        if (model.empty() || !sys::exists(Engine::modelPath(model)) || sys::isDir(Engine::modelPath(model))) { fail(s, "there is no such file: " + model); return; }
        if (chats.anyBusy() || Engine::get().testState().running) { fail(s, "wait until the running tasks are finished"); return; }
        if (model != Engine::get().chosenModel()) {
            Engine::get().stop();
            st.set("vision", "");                             // the matching picture input file is found by itself
            st.set("model", model);
        }
        Engine::get().start();
        json(s, done); return;
    }
    if (r.path == "/api/model/stop") { Engine::get().stop(); json(s, done); return; }
    if (r.path == "/api/image/test") {
        if (chats.anyBusy()) { fail(s, "wait until the running answers are finished"); return; }
        if (!images::startTest(err)) fail(s, err); else json(s, done);
        return;
    }
    if (r.path == "/api/image/stop") { images::stopTest(); json(s, done); return; }
    if (r.path == "/api/lora") {
        bool ok = false;
        if (b.str("action") == "move") ok = loras::move(b.str("file"), b.integer("step", 1) < 0 ? -1 : 1);
        else ok = loras::change(b.str("file"), b.boolean("enabled", false), b.num("weight", 1.0));
        if (!ok) { fail(s, "this LoRA is not there any more"); return; }
        json(s, done); return;
    }
    if (r.path == "/api/user") {
        const std::string file = sys::join(sys::dataDir(), "users.csv"), action = b.str("action"), name = b.str("name"),
                          md5 = sys::lower(b.str("md5"));
        std::vector<User> v = users::load(file);
        size_t i = 0;
        while (i < v.size() && sys::lower(v[i].name) != sys::lower(name)) i++;
        const bool goodMd5 = md5.size() == 32 && md5.find_first_not_of("0123456789abcdef") == std::string::npos;
        if (action == "add") {
            if (!users::validName(name, err)) { fail(s, err); return; }
            if (i < v.size()) { fail(s, "this user exists already"); return; }
            if (!goodMd5) { fail(s, "bad request"); return; }
            User u; u.name = name; u.md5 = md5; v.push_back(u);
        } else {
            if (i >= v.size()) { fail(s, "there is no such user"); return; }
            if (action == "password" && goodMd5) v[i].md5 = md5;
            else if (action == "enable" || action == "disable") v[i].enabled = action == "enable";
            else if (action == "remove") v.erase(v.begin() + i);
            else { fail(s, "bad request"); return; }
        }
        if (!users::save(file, v)) fail(s, "users.csv cannot be written"); else json(s, done);
        return;
    }
    if (r.path == "/api/tool") {
        if (b.str("action") == "remove") agent::forgetTool(b.str("name"));
        json(s, done); return;
    }
    if (r.path == "/api/characters") {                      // the list for Settings; with an id, what that one is told
        if (!desktop) { fail(s, "characters are chosen on the PC itself", 403); return; }
        if (!b.str("show").empty()) {
            done["text"] = sys::toUtf8(characters::prompt(characters::find(b.str("show")), true, st.str("child_age"), st.str("adult") == "on"));
            json(s, done); return;
        }
        std::string problems;
        Json list = Json::array();
        for (auto& c : characters::all(&problems)) {
            Json o = Json::object();
            o["id"] = sys::toUtf8(c.id); o["name"] = sys::toUtf8(c.name); o["category"] = sys::toUtf8(c.category); o["child"] = c.child;
            o["called"] = sys::toUtf8(characters::called(c.id)); o["wake"] = sys::toUtf8(characters::wakeName(c)); o["aliases"] = sys::toUtf8(characters::aliases(c.id));
            const characters::Sound how = characters::sound(c);
            o["speed"] = how.speed; o["pitch"] = how.pitch; o["own_sound"] = how.own;
            o["about"] = sys::toUtf8(c.get("role").empty() ? c.get("traits") : c.get("role") + ": " + c.get("traits"));
            list.push(o);
        }
        done["list"] = list; done["problems"] = sys::toUtf8(problems);
        json(s, done); return;
    }
    if (r.path == "/api/pronounce") {                       // DATA\pronounce.txt: how to say words; with "text" it is saved
        if (!desktop) { fail(s, "this list is edited on the PC itself", 403); return; }
        const std::string file = sys::join(sys::dataDir(), "pronounce.txt");
        if (b.has("text")) {
            const std::string text = b.str("text");
            if (text.size() > 65536) { fail(s, "the list is too long (64 KB at most)"); return; }
            if (!sys::writeFile(file, text)) { fail(s, "DATA\\pronounce.txt cannot be written"); return; }
        }
        std::string text;
        if (sys::fileSize(file) <= 65536) sys::readFile(file, text);
        if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
        done["text"] = text;
        json(s, done); return;
    }
    if (r.path == "/api/settings") {
        // everything is checked before anything is stored
        if (b.has("web_port")) {
            const int v = b.integer("web_port", 0);
            if (v < 1 || v > 65535 || v == desktop_.port) { fail(s, "choose a port between 1 and 65535 that the app does not use itself"); return; }
        }
        const std::string model = sys::trim(b.str("model")), vision = sys::trim(b.str("vision"));
        for (const std::string& f : {model, vision})
            if (!f.empty() && (!sys::exists(Engine::modelPath(f)) || sys::isDir(Engine::modelPath(f)))) { fail(s, "there is no such file: " + f); return; }
        const std::string theirs = sys::trim(b.str("anonymous_model"));
        if (!theirs.empty() && theirs != "same" && (!sys::exists(Engine::modelPath(theirs)) || sys::isDir(Engine::modelPath(theirs)))) { fail(s, "there is no such file: " + theirs); return; }
        const std::string search = sys::trim(b.str("search_url"));
        if (b.has("search_url") && search.rfind("https://", 0) != 0 && search.rfind("http://", 0) != 0) { fail(s, "the search address starts with https://"); return; }
        for (const char* k : {"image_model", "image_vae", "krea_model", "krea_lora", "bakery_path", "curtain_path"}) {
            const std::string f = sys::trim(b.str(k));
            if (!f.empty() && (!sys::exists(Engine::modelPath(f)) || sys::isDir(Engine::modelPath(f)))) { fail(s, "there is no such file: " + f); return; }
        }
        const std::string pfx = sys::trim(b.str("tls_pfx"));
        if (!pfx.empty() && !sys::exists(pfx)) { fail(s, "there is no such file: " + pfx); return; }

        bool reload = false, webChanged = false;
        auto apply = [&](const char* key, const std::string& value, bool* flag) {
            if (st.str(key) != value) { st.set(key, value); if (flag) *flag = true; }
        };
        auto oneOf = [&](const char* key, std::initializer_list<const char*> allowed, bool* flag) {
            if (!b.has(key)) return;
            for (const char* a : allowed) if (b.str(key) == a) apply(key, a, flag);
        };
        auto number = [&](const char* key, int low, int high, bool* flag) {
            if (b.has(key)) apply(key, std::to_string(std::max(low, std::min(high, b.integer(key, low)))), flag);
        };
        if (b.has("character") && characters::find(b.str("character")).id == b.str("character")) apply("character", b.str("character"), nullptr);
        if (b.has("name_for") && characters::find(b.str("name_for")).id == b.str("name_for")) characters::setCalled(b.str("name_for"), b.str("name"));
        if (b.has("aliases_for") && characters::find(b.str("aliases_for")).id == b.str("aliases_for")) characters::setAliases(b.str("aliases_for"), b.str("aliases"));
        if (b.has("sound_for") && characters::find(b.str("sound_for")).id == b.str("sound_for"))
            characters::setSound(b.str("sound_for"), b.num("speed", 0), b.num("pitch", 0));
        oneOf("speech_lang", {"auto", "en", "ru", "uk", "pl", "de", "fr", "es", "it"}, nullptr);
        oneOf("no_russian", {"on", "off"}, nullptr);
        oneOf("adult", {"on", "off"}, nullptr);
        if (characters::current().child && st.str("adult") != "off") st.set("adult", "off");     // a children's character forces it off
        oneOf("child_age", {"2-5", "6-9", "10-14"}, nullptr);
        oneOf("reasoning", {"auto", "none", "minimal", "low", "medium", "high", "xhigh", "max"}, nullptr);
        oneOf("web", {"off", "local", "network"}, &webChanged);
        oneOf("web_tls", {"on", "off"}, &webChanged);
        oneOf("anonymous", {"on", "off"}, nullptr);
        number("web_port", 1, 65535, &webChanged);
        number("context_max", 8192, 1048576, &reload);
        number("agent_steps", 1, 200, nullptr);
        number("command_timeout", 10, 86400, nullptr);
        number("anonymous_max_tokens", 256, 131072, nullptr);
        oneOf("api", {"on", "off"}, nullptr);
        if (st.str("api") == "on" && (st.str("api_key").empty() || b.boolean("api_new_key", false))) st.set("api_key", "dlp-" + sys::randomHex(24));
        oneOf("tray", {"on", "off"}, nullptr);
        oneOf("browser", {"off", "ask", "on"}, nullptr);
        for (const char* k : {"browser_passwords", "browser_purchases", "browser_deletes", "browser_schedules"}) oneOf(k, {"on", "off"}, nullptr);
        oneOf("image_tool", {"ask", "internal", "bakery"}, nullptr);
        oneOf("image_internal", {"on", "off"}, nullptr);
        oneOf("krea_backend", {"", "Auto", "Vulkan", "CUDA", "CPU"}, nullptr);
        oneOf("krea_sampler", {"", "ER-SDE", "Euler"}, nullptr);
        oneOf("krea_scheduler", {"", "beta", "simple"}, nullptr);
        number("krea_steps", 0, 150, nullptr);
        for (const char* k : {"krea_cfg", "krea_lora_strength"})
            if (b.has(k)) { const bool cfg = k[5] == 'c'; char v[16]; snprintf(v, sizeof v, "%.2f", std::max(cfg ? 0.0 : -2.0, std::min(cfg ? 30.0 : 2.0, b.num(k, cfg ? 0.0 : 0.9)))); apply(k, v, nullptr); }
        oneOf("image_backend", {"auto", "cuda", "vulkan", "cpu"}, nullptr);
        oneOf("image_enhance", {"on", "off"}, nullptr);
        oneOf("image_sampler", {"dpm++2m", "dpm++2s_a", "euler", "euler_a", "heun", "dpm2", "lcm", "dpm++2mv2", "er_sde"}, nullptr);
        oneOf("image_scheduler", {"karras", "discrete", "exponential", "ays", "gits", "simple"}, nullptr);
        number("image_steps", 1, 150, nullptr);
        number("anonymous_images", 0, 1000, nullptr);
        if (b.has("image_cfg")) { char v[16]; snprintf(v, sizeof v, "%.1f", std::max(1.0, std::min(30.0, b.num("image_cfg", 6.0)))); apply("image_cfg", v, nullptr); }
        if (b.has("image_negative") && b.str("image_negative").size() < 2000) apply("image_negative", sys::trim(b.str("image_negative")), nullptr);
        for (const char* k : {"image_model", "image_vae", "krea_model", "krea_lora", "bakery_path", "curtain_path"}) if (b.has(k)) apply(k, sys::trim(b.str(k)), nullptr);
        if (b.has("speaker") && b.str("speaker").size() < 40 && b.str("speaker").find_first_of(" \"\r\n") == std::string::npos) apply("speaker", b.str("speaker"), nullptr);
        if (b.has("bakery_path")) media::refresh();
        if (b.has("context")) { const int v = b.integer("context", 0); apply("context", std::to_string(v <= 0 ? 0 : std::max(4096, std::min(1048576, v))), &reload); }
        if (b.has("search_url")) apply("search_url", search, nullptr);
        if (b.has("anonymous_model")) apply("anonymous_model", theirs, nullptr);
        if (b.has("web_host")) apply("web_host", sys::trim(b.str("web_host")), &webChanged);
        if (b.has("tls_pfx")) apply("tls_pfx", pfx, &webChanged);
        if (!b.str("tls_pfx_password").empty()) apply("tls_pfx_password", b.str("tls_pfx_password"), &webChanged);
        if (b.has("model")) apply("model", model, &reload);
        if (b.has("vision")) apply("vision", vision, &reload);
        if (reload && !Engine::get().testState().running) Engine::get().stop();
        if (webChanged) restart_ = true;
        json(s, done); return;
    }
    reply(s, 404, "text/plain", "not found");
}

void WebServer::accept(Listener* l) {
    const SOCKET ls = (SOCKET)l->socket;
    const bool web = l->web, hostCheck = l->hostCheck;
    const int port = l->port;
    const std::shared_ptr<TlsContext> tls = l->tls;
    while (l->running) {
        sockaddr_in from = {}; int n = sizeof from;
        SOCKET c = ::accept(ls, (sockaddr*)&from, &n);
        if (c == INVALID_SOCKET) { if (!l->running) break; Sleep(50); continue; }
        char ip[64] = "";
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        const std::string address = ip;
        {
            std::lock_guard<std::mutex> g(stateMutex_);
            // the window must keep working when the web side is flooded
            if (connections_ >= (web ? 96 : 128) || (web && perAddress_[address] >= 24)) { closesocket(c); continue; }
            connections_++;
            if (web) perAddress_[address]++;
        }
        std::thread([this, c, address, web, port, hostCheck, tls] {
            handle((unsigned long long)c, address, web, port, hostCheck, tls);
            std::lock_guard<std::mutex> g(stateMutex_);
            connections_--;
            if (web && --perAddress_[address] <= 0) perAddress_.erase(address);
        }).detach();
    }
}

bool WebServer::open(Listener& l, int port, bool allInterfaces, int tries, std::string& err) {
    SOCKET ls = INVALID_SOCKET;
    for (int p = port; p < port + tries; p++) {
        ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (ls == INVALID_SOCKET) { err = "cannot create a socket"; return false; }
        BOOL excl = TRUE; setsockopt(ls, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof excl);
        sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_port = htons((u_short)p);
        a.sin_addr.s_addr = htonl(allInterfaces ? INADDR_ANY : INADDR_LOOPBACK);
        if (bind(ls, (sockaddr*)&a, sizeof a) == 0 && listen(ls, 32) == 0) { l.port = p; break; }
        closesocket(ls); ls = INVALID_SOCKET;
    }
    if (ls == INVALID_SOCKET) { err = "port " + std::to_string(port) + " is already used by another program"; return false; }
    l.socket = (unsigned long long)ls; l.running = true;
    Listener* lp = &l;
    l.th = std::thread([this, lp] { accept(lp); });
    return true;
}

void WebServer::close(Listener& l) {
    if (!l.running) return;
    l.running = false;
    closesocket((SOCKET)l.socket);
    if (l.th.joinable()) l.th.join();
    l.tls.reset();
}

void WebServer::restartWeb() {
    std::lock_guard<std::mutex> g(webMutex_);
    close(web_);
    webError_.clear();
    Settings& st = Settings::get();
    const std::string mode = st.str("web");
    if (mode != "local" && mode != "network") return;
    const bool network = mode == "network";
    const bool useTls = network || st.str("web_tls") != "off";   // never plain HTTP over a network
    web_.web = true;
    web_.hostCheck = !useTls;
    if (useTls) {
        auto tls = std::make_shared<TlsContext>();
        if (!tls->init(st.str("tls_pfx"), st.str("tls_pfx_password"), webError_)) { sys::log("web: " + webError_); return; }
        web_.tls = tls;
    }
    const int port = st.num("web_port");
    if (port < 1 || port > 65535 || port == desktop_.port) { webError_ = "web_port is not usable"; web_.tls.reset(); return; }
    if (!open(web_, port, network, 1, webError_)) { sys::log("web: " + webError_); web_.tls.reset(); }
}

bool WebServer::start(std::string& err) {
    desktop_.web = false;
    key_ = sys::randomHex(16);
    int port = Settings::get().num("local_port");
    if (port < 1 || port > 65500) port = 8788;
    if (!open(desktop_, port, false, 20, err)) return false;
    restartWeb();
    quit_ = false;
    // restarts the web listener after settings changes and forgets anonymous visitors who left
    keeper_ = std::thread([this] {
        int tick = 0;
        while (!quit_) {
            Sleep(300);
            if (restart_.exchange(false)) restartWeb();
            if (++tick % 100 == 0) for (auto& t : Auth::get().expiredVisitors()) Chats::get().drop("~" + t);
        }
    });
    return true;
}

void WebServer::stop() {
    quit_ = true;
    if (keeper_.joinable()) keeper_.join();
    { std::lock_guard<std::mutex> g(webMutex_); close(web_); }
    close(desktop_);
    for (int i = 0; i < 300 && connections_ > 0; i++) Sleep(10);
}
