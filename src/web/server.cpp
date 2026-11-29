#include "web/server.h"
#include "core/chats.h"
#include "core/download.h"
#include "core/engine.h"
#include "core/settings.h"
#include "util/sys.h"
#include <ws2tcpip.h>
#include <algorithm>
#include <map>

namespace {
const char* kUser = "default";

struct Req { std::string method, path, query, body; std::map<std::string, std::string> h; };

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

bool readRequest(SOCKET s, Req& r, const std::string& cookieName, const std::string& key) {
    std::string buf; char tmp[16384];
    size_t hend;
    while ((hend = buf.find("\r\n\r\n")) == std::string::npos) {
        if (buf.size() > 32768) return false;
        int k = recv(s, tmp, sizeof tmp, 0);
        if (k <= 0) return false;
        buf.append(tmp, k);
    }
    size_t le = buf.find("\r\n");
    std::string first = buf.substr(0, le);
    size_t a = first.find(' '), b = first.rfind(' ');
    if (a == std::string::npos || b <= a) return false;
    r.method = first.substr(0, a);
    std::string target = first.substr(a + 1, b - a - 1);
    size_t q = target.find('?');
    r.path = urlDecode(target.substr(0, q));
    if (q != std::string::npos) r.query = target.substr(q + 1);
    for (size_t pos = le + 2; pos < hend;) {
        size_t nx = buf.find("\r\n", pos);
        std::string line = buf.substr(pos, nx - pos);
        size_t c = line.find(':');
        if (c != std::string::npos) r.h[sys::lower(sys::trim(line.substr(0, c)))] = sys::trim(line.substr(c + 1));
        pos = nx + 2;
    }
    const size_t want = r.h.count("content-length") ? (size_t)strtoull(r.h["content-length"].c_str(), nullptr, 10) : 0;
    if (want > 48u * 1024 * 1024) return false;
    // only callers who know the key may send a body
    if (want && r.h["cookie"].find(cookieName + "=" + key) == std::string::npos) return false;
    r.body = buf.substr(hend + 4);
    while (r.body.size() < want) {
        int k = recv(s, tmp, sizeof tmp, 0);
        if (k <= 0) return false;
        r.body.append(tmp, k);
    }
    r.body.resize(want);
    return true;
}

void reply(SOCKET s, int code, const std::string& type, const std::string& body, const std::string& extra = "") {
    const char* text = code == 200 ? "OK" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 403 ? "Forbidden" : "Not Found";
    std::string h = "HTTP/1.1 " + std::to_string(code) + " " + text + "\r\nContent-Type: " + type +
                    "\r\nContent-Length: " + std::to_string(body.size()) +
                    "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n" +
                    extra + "\r\n";
    const std::string all = h + body;
    size_t off = 0;
    while (off < all.size()) {
        int n = send(s, all.data() + off, (int)std::min<size_t>(all.size() - off, 1 << 20), 0);
        if (n <= 0) return;
        off += n;
    }
}
void json(SOCKET s, const Json& j, int code = 200) { reply(s, code, "application/json; charset=utf-8", j.dump()); }
void fail(SOCKET s, const std::string& why) { Json j = Json::object(); j["error"] = why; json(s, j, 400); }

std::string mimeOf(const std::string& p) {
    const std::string l = sys::lower(p);
    auto ends = [&](const char* e) { size_t n = strlen(e); return l.size() >= n && l.compare(l.size() - n, n, e) == 0; };
    if (ends(".png")) return "image/png";
    if (ends(".jpg") || ends(".jpeg")) return "image/jpeg";
    if (ends(".gif")) return "image/gif";
    if (ends(".webp")) return "image/webp";
    if (ends(".bmp")) return "image/bmp";
    return "application/octet-stream";          // everything else is downloaded, never rendered
}

// "uploads/name" inside the user's folder, nothing else
bool safeUpload(const std::string& rel) {
    if (rel.rfind("uploads/", 0) != 0) return false;
    const std::string n = rel.substr(8);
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

Json stateJson(const std::string& chat, long long rev) {
    Engine& e = Engine::get();
    Settings& st = Settings::get();
    Json j = Json::object();

    const EngineInfo i = e.info();
    Json en = Json::object();
    en["phase"] = i.phase; en["error"] = i.error; en["model"] = i.model; en["backend"] = i.backend; en["device"] = i.device;
    en["context"] = i.context; en["parallel"] = i.parallel; en["vision"] = i.vision; en["loadSeconds"] = i.loadSeconds;
    j["engine"] = en;

    Json setup = Json::object();
    Json packs = Json::array();
    bool ready = true;
    for (auto& p : catalog()) {
        const bool inst = packInstalled(p);
        // the required model counts as present when any other model file is there
        if (p.required && !inst && !(p.id == "model" && !e.chosenModel().empty())) ready = false;
        Json o = Json::object();
        o["id"] = p.id; o["label"] = p.label; o["note"] = p.note; o["size"] = sys::humanSize(p.bytes());
        o["installed"] = inst; o["required"] = p.required;
        packs.push(o);
    }
    setup["packs"] = packs; setup["ready"] = ready;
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
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    setup["ramGB"] = ms.ullTotalPhys / 1073741824.0; setup["freeGB"] = ms.ullAvailPhys / 1073741824.0;
    wchar_t sysdir[MAX_PATH]; GetSystemDirectoryW(sysdir, MAX_PATH);
    bool vc = true;
    for (const char* n : {"msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"})
        vc = vc && (sys::exists(sys::narrow(sysdir) + "\\" + n) || sys::exists(sys::join(sys::runtimeDir(), n)));
    setup["vcMissing"] = !vc;
    Json set = Json::object();
    set["backend"] = st.str("backend"); set["context"] = st.num("context"); set["reasoning"] = st.str("reasoning");
    setup["settings"] = set;
    j["setup"] = setup;

    j["chats"] = Chats::get().list(kUser);
    j["tasks"] = Chats::get().tasks(kUser);
    if (!chat.empty()) {
        const long long now = Chats::get().rev(kUser, chat);
        if (now && now != rev) j["chat"] = Chats::get().view(kUser, chat);
        j["chatGone"] = now == 0;
    }
    return j;
}
}  // namespace

WebServer& WebServer::get() { static WebServer w; return w; }
std::string WebServer::origin() const { return "http://127.0.0.1:" + std::to_string(port_); }
std::string WebServer::url() const { return origin() + "/?key=" + key_; }

void WebServer::handle(unsigned long long sk) {
    SOCKET s = (SOCKET)sk;
    DWORD to = 20000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&to, sizeof to);
    const std::string cookie = "dlp" + std::to_string(port_);
    Req r;
    do {
        if (!readRequest(s, r, cookie, key_)) break;
        // DNS-rebinding guard
        const std::string host = sys::lower(r.h["host"]), p = std::to_string(port_);
        if (host != "127.0.0.1:" + p && host != "localhost:" + p) { reply(s, 403, "text/plain", "forbidden"); break; }
        if (r.method == "GET" && r.path == "/" && param(r.query, "key") == key_) {
            // store the key in a cookie and take it out of the address
            reply(s, 200, "text/html; charset=utf-8", "<!doctype html><meta http-equiv=\"refresh\" content=\"0;url=/\">",
                  "Set-Cookie: " + cookie + "=" + key_ + "; Path=/; HttpOnly; SameSite=Strict\r\n");
            break;
        }
        if (r.h["cookie"].find(cookie + "=" + key_) == std::string::npos) {
            reply(s, 401, "text/plain; charset=utf-8", "Open the address shown by Dopplers LLM Play (it contains ?key=...)."); break;
        }
        if (r.method == "POST" && r.h["x-play"] != "1") { reply(s, 403, "text/plain", "forbidden"); break; }

        if (r.method == "GET" && r.path == "/") {
            HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(101), (LPCWSTR)RT_RCDATA);
            HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
            if (!mem) { reply(s, 404, "text/plain", "page missing"); break; }
            reply(s, 200, "text/html; charset=utf-8", std::string((const char*)LockResource(mem), SizeofResource(nullptr, res)));
            break;
        }
        if (r.method == "GET" && r.path == "/api/state") {
            json(s, stateJson(param(r.query, "chat"), atoll(param(r.query, "rev").c_str()))); break;
        }
        if (r.method == "GET" && r.path.rfind("/file/", 0) == 0) {
            const std::string rel = r.path.substr(6);
            std::string data;
            if (!safeUpload(rel) || !sys::readFile(sys::join(Chats::userDir(kUser), rel), data)) { reply(s, 404, "text/plain", "not found"); break; }
            const std::string mime = mimeOf(rel);
            reply(s, 200, mime, data, mime.rfind("image/", 0) == 0 ? "" : "Content-Disposition: attachment\r\n");
            break;
        }
        if (r.method != "POST") { reply(s, 404, "text/plain", "not found"); break; }

        if (r.path == "/api/upload") {
            const std::string rel = "uploads/" + sys::timestamp() + "-" + sys::randomHex(2) + "-" + safeName(param(r.query, "name"));
            if (!safeUpload(rel) || !sys::writeFile(sys::join(Chats::userDir(kUser), rel), r.body)) { fail(s, "cannot save the file"); break; }
            Json j = Json::object(); j["path"] = rel; json(s, j); break;
        }
        bool ok; const Json b = Json::parse(r.body.empty() ? "{}" : r.body, &ok);
        if (!ok) { fail(s, "bad request"); break; }
        Json done = Json::object(); done["ok"] = true;
        std::string err;
        if (r.path == "/api/new") { done["id"] = Chats::get().create(kUser); json(s, done); break; }
        if (r.path == "/api/send") {
            std::vector<std::string> files;
            for (auto& f : b.get("files").a) if (safeUpload(f.asStr())) files.push_back(f.asStr());
            if (!Chats::get().send(kUser, b.str("chat"), b.str("text"), files, b.str("reasoning"), err)) fail(s, err); else json(s, done);
            break;
        }
        if (r.path == "/api/stop") { Chats::get().stop(kUser, b.str("chat")); json(s, done); break; }
        if (r.path == "/api/download") {
            std::vector<std::string> ids;
            for (auto& x : b.get("ids").a) ids.push_back(x.asStr());
            if (!Downloader::get().start(ids, err)) fail(s, err); else json(s, done);
            break;
        }
        if (r.path == "/api/download/cancel") { Downloader::get().cancel(); json(s, done); break; }
        if (r.path == "/api/engine") {
            if (b.str("action") == "stop") Engine::get().stop(); else Engine::get().start();
            json(s, done); break;
        }
        if (r.path == "/api/settings") {
            Settings& st = Settings::get();
            bool restart = false;
            auto apply = [&](const char* key, const std::string& value, bool reload) {
                if (st.str(key) != value) { st.set(key, value); restart |= reload; }
            };
            if (b.has("backend")) {
                const std::string v = b.str("backend");
                if (v == "auto" || v == "cuda" || v == "vulkan" || v == "cpu") apply("backend", v, true);
            }
            if (b.has("model")) for (auto& m : Engine::get().models()) if (m == b.str("model")) {
                if (st.str("model") != m) { apply("model", m, true); st.set("mmproj", ""); }
            }
            if (b.has("context")) apply("context", std::to_string(std::max(0, std::min(1048576, b.integer("context", 0)))), true);
            if (b.has("reasoning")) {
                const std::string v = b.str("reasoning");
                for (const char* a : {"auto", "none", "minimal", "low", "medium", "high", "xhigh", "max"}) if (v == a) apply("reasoning", v, false);
            }
            if (restart) { Engine::get().stop(); }
            json(s, done); break;
        }
        reply(s, 404, "text/plain", "not found");
    } while (false);
    shutdown(s, SD_SEND);
    closesocket(s);
}

bool WebServer::start(int port, std::string& err) {
    if (running_) return true;
    SOCKET ls = INVALID_SOCKET;
    for (int p = port; p < port + 20; p++) {
        ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (ls == INVALID_SOCKET) { err = "cannot create a socket"; return false; }
        BOOL excl = TRUE; setsockopt(ls, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof excl);
        sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_port = htons((u_short)p); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(ls, (sockaddr*)&a, sizeof a) == 0 && listen(ls, 32) == 0) { port_ = p; break; }
        closesocket(ls); ls = INVALID_SOCKET;
    }
    if (ls == INVALID_SOCKET) { err = "no free port near " + std::to_string(port); return false; }
    key_ = sys::randomHex(16);
    listen_ = (unsigned long long)ls; running_ = true;
    th_ = std::thread([this] {
        while (running_) {
            SOCKET c = accept((SOCKET)listen_, nullptr, nullptr);
            if (c == INVALID_SOCKET) { if (!running_) break; Sleep(50); continue; }
            if (connections_ >= 64) { closesocket(c); continue; }
            connections_++;
            std::thread([this, c] { handle((unsigned long long)c); connections_--; }).detach();
        }
    });
    return true;
}

void WebServer::stop() {
    if (!running_) return;
    running_ = false;
    closesocket((SOCKET)listen_);
    if (th_.joinable()) th_.join();
    for (int i = 0; i < 200 && connections_ > 0; i++) Sleep(10);
}
