#include "core/chats.h"
#include "core/engine.h"
#include "core/settings.h"
#include "util/sys.h"
#include <algorithm>

namespace {
bool validId(const std::string& id) {
    return !id.empty() && id.size() < 48 &&
           id.find_first_not_of("0123456789abcdef-") == std::string::npos;
}
bool isImage(const std::string& p) {
    std::string l = sys::lower(p);
    for (const char* e : {".png", ".jpg", ".jpeg", ".bmp", ".gif", ".webp"})
        if (l.size() > strlen(e) && l.compare(l.size() - strlen(e), strlen(e), e) == 0) return true;
    return false;
}
std::string mimeOfImage(const std::string& p) {
    std::string l = sys::lower(p);
    if (l.find(".png") != std::string::npos) return "image/png";
    if (l.find(".gif") != std::string::npos) return "image/gif";
    if (l.find(".bmp") != std::string::npos) return "image/bmp";
    if (l.find(".webp") != std::string::npos) return "image/webp";
    return "image/jpeg";
}
std::string titleFrom(const std::string& text) {
    std::string t = sys::trim(text.substr(0, text.find('\n')));
    size_t chars = 0, cut = 0;
    while (cut < t.size() && chars < 40) { cut++; while (cut < t.size() && (t[cut] & 0xC0) == 0x80) cut++; chars++; }
    if (cut < t.size()) t = t.substr(0, cut) + "...";
    return t.empty() ? "New chat" : t;
}
}

Chats& Chats::get() { static Chats c; return c; }

std::string Chats::userDir(const std::string& user) { return sys::join(sys::outputDir(), user); }

void Chats::start() {
    sys::makeDirs(sys::join(userDir("default"), "chats"));
    sys::makeDirs(userDir("anonymous"));
    const int n = std::max(1, std::min(8, Settings::get().num("parallel")));
    for (int i = 0; i < n; i++) workers_.emplace_back([this] { worker(); });
}

void Chats::shutdown() {
    {
        std::lock_guard<std::mutex> g(m_);
        quit_ = true;
        for (auto& j : queue_) j->cancel = true;
        for (auto& j : active_) j->cancel = true;
    }
    cv_.notify_all();
    for (auto& t : workers_) if (t.joinable()) t.join();
    workers_.clear();
}

void Chats::load(const std::string& user) {          // m_ is held
    if (!loaded_.insert(user).second) return;
    const std::string dir = sys::join(userDir(user), "chats");
    std::vector<std::string> files;
    sys::listFiles(dir, files, 0);
    for (auto& f : files) {
        if (f.size() < 6 || f.compare(f.size() - 5, 5, ".json") != 0) continue;
        std::string text; bool ok = false;
        if (!sys::readFile(sys::join(dir, f), text)) continue;
        Json j = Json::parse(text, &ok);
        const std::string id = f.substr(0, f.size() - 5);
        if (ok && validId(id)) users_[user][id].doc = j;
        else sys::log("unreadable chat file left alone: " + f);
    }
}

void Chats::save(const std::string& user, Chat& c) {
    c.doc["updated"] = (long long)sys::epoch();
    c.rev++;
    if (!sys::writeFile(sys::join(userDir(user), "chats\\" + c.doc.str("id") + ".json"), c.doc.dump(1)))
        sys::log("cannot save chat " + c.doc.str("id"));
}

Chats::Chat* Chats::find(const std::string& user, const std::string& id) {
    load(user);
    auto& m = users_[user];
    auto it = m.find(id);
    return it == m.end() ? nullptr : &it->second;
}

std::string Chats::create(const std::string& user) {
    std::lock_guard<std::mutex> g(m_);
    load(user);
    for (auto& kv : users_[user]) if (kv.second.doc.get("messages").a.empty()) return kv.first;   // reuse an empty one
    const std::string id = sys::timestamp() + "-" + sys::randomHex(3);
    Chat& c = users_[user][id];
    c.doc = Json::object();
    c.doc["id"] = id; c.doc["title"] = "New chat"; c.doc["created"] = (long long)sys::epoch();
    c.doc["messages"] = Json::array();
    save(user, c);
    return id;
}

Json Chats::list(const std::string& user) {
    std::lock_guard<std::mutex> g(m_);
    load(user);
    std::vector<std::pair<std::pair<double, std::string>, Json>> v;
    for (auto& kv : users_[user]) {
        Json o = Json::object();
        o["id"] = kv.first; o["title"] = kv.second.doc.str("title"); o["updated"] = kv.second.doc.get("updated");
        bool busy = false;
        for (auto& j : active_) busy |= j->user == user && j->chat == kv.first;
        for (auto& j : queue_) busy |= j->user == user && j->chat == kv.first;
        o["busy"] = busy;
        v.push_back({{kv.second.doc.num("updated", 0), kv.first}, o});
    }
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    Json out = Json::array();
    for (auto& x : v) out.push(x.second);
    return out;
}

long long Chats::rev(const std::string& user, const std::string& id) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(user, id);
    return c ? c->rev : 0;
}

Json Chats::view(const std::string& user, const std::string& id) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(user, id);
    if (!c) return Json();
    Json o = c->doc;
    o["rev"] = c->rev;
    return o;
}

bool Chats::send(const std::string& user, const std::string& id, const std::string& text,
                 const std::vector<std::string>& files, const std::string& reasoning, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(user, id);
    if (!c) { err = "this chat no longer exists"; return false; }
    if (sys::trim(text).empty() && files.empty()) { err = "the message is empty"; return false; }
    for (auto& j : active_) if (j->user == user && j->chat == id) { err = "wait for the answer or press Stop"; return false; }
    for (auto& j : queue_) if (j->user == user && j->chat == id) { err = "wait for the answer or press Stop"; return false; }
    Json msg = Json::object();
    msg["role"] = "user"; msg["text"] = text;
    Json fl = Json::array();
    for (auto& f : files) fl.push(f);
    msg["files"] = fl;
    if (c->doc.get("messages").a.empty()) c->doc["title"] = titleFrom(text);
    c->doc["messages"].push(msg);
    save(user, *c);
    auto job = std::make_shared<Job>();
    job->user = user; job->chat = id; job->title = c->doc.str("title"); job->reasoning = reasoning;
    queue_.push_back(job);
    cv_.notify_one();
    return true;
}

void Chats::stop(const std::string& user, const std::string& id) {
    std::lock_guard<std::mutex> g(m_);
    for (auto& j : active_) if (j->user == user && j->chat == id) j->cancel = true;
    for (size_t i = 0; i < queue_.size(); i++)
        if (queue_[i]->user == user && queue_[i]->chat == id) { queue_.erase(queue_.begin() + i); break; }
}

Json Chats::tasks(const std::string& user) {
    std::lock_guard<std::mutex> g(m_);
    Json out = Json::array();
    auto add = [&](const std::shared_ptr<Job>& j) {
        if (j->user != user) return;
        Json o = Json::object();
        o["chat"] = j->chat; o["title"] = j->title; o["phase"] = j->phase;
        o["seconds"] = j->started ? sys::now() - j->started : 0.0;
        o["tokens"] = j->tokens; o["speed"] = j->speed; o["promptDone"] = j->promptDone; o["promptTotal"] = j->promptTotal;
        o["text"] = j->text; o["thought"] = j->thought;
        out.push(o);
    };
    for (auto& j : active_) add(j);
    for (auto& j : queue_) add(j);
    return out;
}

void Chats::worker() {
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock<std::mutex> g(m_);
            cv_.wait(g, [this] { return quit_ || !queue_.empty(); });
            if (quit_) return;
            job = queue_.front(); queue_.pop_front();
            job->started = sys::now(); job->phase = "loading model";
            active_.push_back(job);
        }
        run(job);
    }
}

// The chat as the engine expects it. Attached pictures go in as image parts, text files as text.
Json Chats::engineMessages(const std::string& user, const Json& doc) {
    const bool vision = Engine::get().info().vision;
    Json out = Json::array();
    for (auto& m : doc.get("messages").a) {
        const std::string role = m.str("role");
        if (role != "user" && role != "assistant") continue;
        std::string text = m.str("text");
        if (role == "assistant" && text.empty()) continue;
        std::vector<Json> images;
        for (auto& f : m.get("files").a) {
            const std::string rel = f.asStr(), path = sys::join(userDir(user), rel), name = sys::fileName(path);
            std::string data;
            if (isImage(rel)) {
                if (vision && sys::readFile(path, data)) {
                    Json url = Json::object(); url["url"] = "data:" + mimeOfImage(rel) + ";base64," + sys::base64(data);
                    Json part = Json::object(); part["type"] = "image_url"; part["image_url"] = url;
                    images.push_back(part);
                } else text += "\n[attached picture " + name + ": this model cannot see pictures]";
            } else if (sys::readFile(path, data)) {
                if (data.find('\0') != std::string::npos) text += "\n[attached file " + name + ": binary, not readable as text]";
                else {
                    if (data.size() > 200000) data = data.substr(0, 200000) + "\n[the rest of the file is cut off]";
                    text += "\n\nAttached file \"" + name + "\":\n```\n" + data + "\n```";
                }
            }
        }
        Json o = Json::object(); o["role"] = role;
        if (images.empty()) o["content"] = text;
        else {
            Json parts = Json::array();
            for (auto& i : images) parts.push(i);
            Json t = Json::object(); t["type"] = "text"; t["text"] = text; parts.push(t);
            o["content"] = parts;
        }
        out.push(o);
    }
    return out;
}

void Chats::run(const std::shared_ptr<Job>& job) {
    Engine& eng = Engine::get();
    std::string err;
    Reply r;
    if (eng.waitReady(job->cancel, err)) {
        Json doc;
        { std::lock_guard<std::mutex> g(m_); Chat* c = find(job->user, job->chat); if (c) doc = c->doc; job->phase = "reading"; }
        const Json messages = engineMessages(job->user, doc);
        std::string effort = job->reasoning.empty() ? Settings::get().str("reasoning") : job->reasoning;
        if (effort == "auto" || effort.empty()) effort = eng.info().backend == "cpu" ? "low" : "medium";
        r = eng.chat(messages, effort, job->cancel, [&](const Delta& d) {
            std::lock_guard<std::mutex> g(m_);
            if (d.promptDone >= 0 && job->text.empty() && job->thought.empty()) { job->promptDone = d.promptDone; job->promptTotal = d.promptTotal; }
            if (!d.reasoning.empty()) { job->thought += d.reasoning; job->phase = "thinking"; job->tokens++; }
            if (!d.text.empty()) { job->text += d.text; job->phase = "answering"; job->tokens++; }
            const double dt = sys::now() - job->started;
            job->speed = dt > 0 ? job->tokens / dt : 0;
        });
    } else { r.error = err; r.cancelled = job->cancel; }

    std::lock_guard<std::mutex> g(m_);
    if (Chat* c = find(job->user, job->chat)) {
        Json m = Json::object();
        m["role"] = "assistant"; m["text"] = job->text;
        if (!job->thought.empty()) m["thought"] = job->thought;
        if (!r.error.empty() && !r.cancelled) m["error"] = r.error;
        if (r.cancelled) m["note"] = "stopped";
        else if (r.finish == "length") m["note"] = "cut off: the context is full";
        if (r.tokens) { m["tokens"] = r.tokens; m["speed"] = r.tokensPerSecond; m["promptTokens"] = r.promptTokens; }
        m["seconds"] = sys::now() - job->started;
        c->doc["messages"].push(m);
        save(job->user, *c);
    }
    active_.erase(std::remove(active_.begin(), active_.end(), job), active_.end());
}
