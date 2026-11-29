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
// one line, no control characters, at most `limit` characters
std::string cleanName(const std::string& s, size_t limit) {
    std::string t;
    for (unsigned char c : s) t += c < 32 ? ' ' : (char)c;
    t = sys::trim(t);
    size_t chars = 0, cut = 0;
    while (cut < t.size() && chars < limit) { cut++; while (cut < t.size() && (t[cut] & 0xC0) == 0x80) cut++; chars++; }
    return sys::trim(t.substr(0, cut));
}
std::string titleFrom(const std::string& text) {
    const std::string first = sys::trim(text.substr(0, text.find('\n')));
    std::string t = cleanName(first, 40);
    if (t.size() < first.size()) t += "...";
    return t.empty() ? "New chat" : t;
}
}

Chats& Chats::get() { static Chats c; return c; }

std::string Chats::userDir(const std::string& owner) {
    return sys::join(sys::outputDir(), anonymous(owner) ? "anonymous\\" + owner.substr(1) : owner);
}

void Chats::start() {
    sys::removeTree(sys::join(sys::outputDir(), "anonymous"));      // anonymous files never outlive the app
    sys::makeDirs(sys::join(userDir("default"), "chats"));
    sys::makeDirs(sys::join(sys::outputDir(), "anonymous"));
    parallel_ = std::max(1, std::min(8, Settings::get().num("parallel")));
    for (int i = 0; i < parallel_; i++) workers_.emplace_back([this] { worker(); });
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
    sys::removeTree(sys::join(sys::outputDir(), "anonymous"));
}

void Chats::load(const std::string& owner) {          // m_ is held
    if (anonymous(owner) || !loaded_.insert(owner).second) return;
    const std::string dir = sys::join(userDir(owner), "chats");
    std::vector<std::string> files;
    sys::listFiles(dir, files, 0);
    for (auto& f : files) {
        if (f.size() < 6 || f.compare(f.size() - 5, 5, ".json") != 0) continue;
        std::string text; bool ok = false;
        if (!sys::readFile(sys::join(dir, f), text)) continue;
        Json j = Json::parse(text, &ok);
        const std::string id = f.substr(0, f.size() - 5);
        if (ok && validId(id)) users_[owner][id].doc = j;
        else sys::log("unreadable chat file left alone: " + f);
    }
    auto& v = groups_[owner];
    std::string text; bool ok = false;
    if (sys::readFile(sys::join(userDir(owner), "groups.json"), text)) {
        const Json j = Json::parse(text, &ok);
        for (auto& g : j.get("groups").a) if (!g.asStr().empty()) v.push_back(g.asStr());
    }
    for (auto& kv : users_[owner]) {                  // a group named by a chat always exists
        const std::string g = kv.second.doc.str("group");
        if (!g.empty() && std::find(v.begin(), v.end(), g) == v.end()) v.push_back(g);
    }
}

void Chats::save(const std::string& owner, Chat& c, bool touch) {
    if (touch) c.doc["updated"] = (long long)sys::epoch();
    c.rev++;
    if (anonymous(owner)) return;
    if (!sys::writeFile(sys::join(userDir(owner), "chats\\" + c.doc.str("id") + ".json"), c.doc.dump(1)))
        sys::log("cannot save chat " + c.doc.str("id"));
}

void Chats::saveGroups(const std::string& owner) {
    Json a = Json::array();
    for (auto& g : groups_[owner]) a.push(g);
    Json j = Json::object(); j["groups"] = a;
    if (!sys::writeFile(sys::join(userDir(owner), "groups.json"), j.dump(1))) sys::log("cannot save the chat groups");
}

Chats::Chat* Chats::find(const std::string& owner, const std::string& id) {
    load(owner);
    auto u = users_.find(owner);
    if (u == users_.end()) return nullptr;
    auto it = u->second.find(id);
    return it == u->second.end() ? nullptr : &it->second;
}

bool Chats::busy(const std::string& owner, const std::string& id) {
    for (auto& j : active_) if (j->user == owner && j->chat == id) return true;
    for (auto& j : queue_) if (j->user == owner && j->chat == id) return true;
    return false;
}

std::string Chats::create(const std::string& owner, const std::string& group) {
    std::lock_guard<std::mutex> g(m_);
    load(owner);
    const auto& gv = groups_[owner];
    const std::string gr = std::find(gv.begin(), gv.end(), group) != gv.end() ? group : "";
    for (auto& kv : users_[owner])                    // reuse an empty one
        if (kv.second.doc.get("messages").a.empty() && kv.second.doc.str("group") == gr) return kv.first;
    const std::string id = sys::timestamp() + "-" + sys::randomHex(3);
    Chat& c = users_[owner][id];
    c.doc = Json::object();
    c.doc["id"] = id; c.doc["title"] = "New chat"; c.doc["created"] = (long long)sys::epoch();
    if (!gr.empty()) c.doc["group"] = gr;
    c.doc["messages"] = Json::array();
    save(owner, c);
    return id;
}

Json Chats::list(const std::string& owner) {
    std::lock_guard<std::mutex> g(m_);
    load(owner);
    std::vector<std::pair<std::pair<double, std::string>, Json>> v;
    for (auto& kv : users_[owner]) {
        Json o = Json::object();
        o["id"] = kv.first; o["title"] = kv.second.doc.str("title"); o["group"] = kv.second.doc.str("group");
        o["updated"] = kv.second.doc.get("updated"); o["busy"] = busy(owner, kv.first);
        v.push_back({{kv.second.doc.num("updated", 0), kv.first}, o});
    }
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    Json out = Json::array();
    for (auto& x : v) out.push(x.second);
    return out;
}

Json Chats::groups(const std::string& owner) {
    std::lock_guard<std::mutex> g(m_);
    load(owner);
    Json out = Json::array();
    for (auto& x : groups_[owner]) out.push(x);
    return out;
}

long long Chats::rev(const std::string& owner, const std::string& id) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    return c ? c->rev : 0;
}

Json Chats::view(const std::string& owner, const std::string& id) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) return Json();
    Json o = c->doc;
    o["rev"] = c->rev;
    return o;
}

bool Chats::send(const std::string& owner, const std::string& id, const std::string& text,
                 const std::vector<std::string>& files, const std::string& reasoning, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) { err = "this chat no longer exists"; return false; }
    if (sys::trim(text).empty() && files.empty()) { err = "the message is empty"; return false; }
    if (text.size() > 600000) { err = "the message is too long"; return false; }
    if (busy(owner, id)) { err = "wait for the answer or press Stop"; return false; }
    int mine = 0;
    for (auto& j : active_) mine += j->user == owner;
    for (auto& j : queue_) mine += j->user == owner;
    if (mine >= (anonymous(owner) ? 1 : 4) || queue_.size() >= 50) { err = "too many answers are waiting: try again when one is finished"; return false; }
    if (anonymous(owner) && c->doc.get("messages").a.size() >= 60) { err = "this anonymous chat is full: reload the page to start a new one"; return false; }
    Json msg = Json::object();
    msg["role"] = "user"; msg["text"] = text;
    Json fl = Json::array();
    for (auto& f : files) fl.push(f);
    msg["files"] = fl;
    if (c->doc.get("messages").a.empty() && c->doc.str("title") == "New chat") c->doc["title"] = titleFrom(text);
    c->doc["messages"].push(msg);
    save(owner, *c);
    auto job = std::make_shared<Job>();
    job->user = owner; job->chat = id; job->title = c->doc.str("title"); job->reasoning = reasoning;
    queue_.push_back(job);
    cv_.notify_all();
    return true;
}

void Chats::stop(const std::string& owner, const std::string& id) {
    std::lock_guard<std::mutex> g(m_);
    for (auto& j : active_) if (j->user == owner && j->chat == id) j->cancel = true;
    for (size_t i = 0; i < queue_.size(); i++)
        if (queue_[i]->user == owner && queue_[i]->chat == id) { queue_.erase(queue_.begin() + i); break; }
}

bool Chats::rename(const std::string& owner, const std::string& id, const std::string& title, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) { err = "this chat no longer exists"; return false; }
    const std::string t = cleanName(title, 80);
    if (t.empty()) { err = "the name is empty"; return false; }
    c->doc["title"] = t;
    save(owner, *c, false);
    return true;
}

bool Chats::move(const std::string& owner, const std::string& id, const std::string& group, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) { err = "this chat no longer exists"; return false; }
    const std::string name = cleanName(group, 60);
    auto& v = groups_[owner];
    if (!name.empty() && std::find(v.begin(), v.end(), name) == v.end()) {     // moving to a new name creates the group
        if (v.size() >= 100) { err = "too many groups"; return false; }
        v.push_back(name); saveGroups(owner);
    }
    c->doc["group"] = name;
    save(owner, *c, false);
    return true;
}

std::string Chats::fork(const std::string& owner, const std::string& id, int upto, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) { err = "this chat no longer exists"; return ""; }
    if (users_[owner].size() >= 5000) { err = "too many chats"; return ""; }
    Json doc = c->doc;
    const std::string nid = sys::timestamp() + "-" + sys::randomHex(3);
    doc["id"] = nid; doc["created"] = (long long)sys::epoch();
    doc["title"] = cleanName(c->doc.str("title"), 70) + " (fork)";
    Json msgs = Json::array();
    const auto& all = c->doc.get("messages").a;
    for (size_t i = 0; i < all.size() && (upto < 0 || (int)i <= upto); i++) msgs.push(all[i]);
    doc["messages"] = msgs;
    Chat& n = users_[owner][nid];
    n.doc = doc;
    save(owner, n);
    return nid;
}

bool Chats::erase(const std::string& owner, const std::string& id, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) { err = "this chat no longer exists"; return false; }
    for (auto& j : active_) if (j->user == owner && j->chat == id) j->cancel = true;
    for (size_t i = queue_.size(); i-- > 0;)
        if (queue_[i]->user == owner && queue_[i]->chat == id) queue_.erase(queue_.begin() + i);
    const std::string file = sys::join(userDir(owner), "chats\\" + id + ".json");
    if (sys::exists(file) && !sys::removeFile(file)) { err = "the chat file cannot be removed"; return false; }
    // uploads go too, unless another chat (a fork) still shows them
    std::set<std::string> mine, others;
    for (auto& kv : users_[owner])
        for (auto& m : kv.second.doc.get("messages").a)
            for (auto& f : m.get("files").a) (kv.first == id ? mine : others).insert(f.asStr());
    for (auto& f : mine)
        if (!others.count(f) && f.rfind("uploads/", 0) == 0 && f.find("..") == std::string::npos)
            sys::removeFile(sys::join(userDir(owner), f));
    users_[owner].erase(id);
    return true;
}

bool Chats::group(const std::string& owner, const std::string& action, const std::string& name, const std::string& to, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    load(owner);
    auto& v = groups_[owner];
    const std::string n = cleanName(name, 60);
    auto it = std::find(v.begin(), v.end(), n);
    if (action == "create") {
        if (n.empty()) { err = "the name is empty"; return false; }
        if (it != v.end()) { err = "this group exists already"; return false; }
        if (v.size() >= 100) { err = "too many groups"; return false; }
        v.push_back(n);
    } else {
        if (it == v.end()) { err = "this group no longer exists"; return false; }
        std::string next;
        if (action == "rename") {
            next = cleanName(to, 60);
            if (next.empty()) { err = "the name is empty"; return false; }
            if (next != n && std::find(v.begin(), v.end(), next) != v.end()) { err = "this group exists already"; return false; }
            *it = next;
        } else if (action == "delete") v.erase(it);
        else { err = "unknown action"; return false; }
        for (auto& kv : users_[owner])
            if (kv.second.doc.str("group") == n) { kv.second.doc["group"] = next; save(owner, kv.second, false); }
    }
    saveGroups(owner);
    return true;
}

void Chats::drop(const std::string& owner) {
    if (!anonymous(owner)) return;
    {
        std::lock_guard<std::mutex> g(m_);
        for (auto& j : active_) if (j->user == owner) j->cancel = true;
        for (size_t i = queue_.size(); i-- > 0;) if (queue_[i]->user == owner) queue_.erase(queue_.begin() + i);
        users_.erase(owner);
        groups_.erase(owner);
    }
    sys::removeTree(userDir(owner));
}

Json Chats::tasks(const std::string& owner) {
    std::lock_guard<std::mutex> g(m_);
    Json out = Json::array();
    auto add = [&](const std::shared_ptr<Job>& j, int ahead) {
        if (j->user != owner) return;
        Json o = Json::object();
        o["chat"] = j->chat; o["title"] = j->title; o["phase"] = j->phase;
        o["seconds"] = j->started ? sys::now() - j->started : 0.0;
        o["tokens"] = j->tokens; o["speed"] = j->speed; o["promptDone"] = j->promptDone; o["promptTotal"] = j->promptTotal;
        o["text"] = j->text; o["thought"] = j->thought; o["ahead"] = ahead;
        out.push(o);
    };
    for (auto& j : active_) add(j, 0);
    int ahead = 0;
    for (auto& j : queue_) add(j, ++ahead);
    return out;
}

// Logged-in users come first, and anonymous visitors never occupy every place.
std::shared_ptr<Chats::Job> Chats::nextJob() {
    int guests = 0;
    for (auto& j : active_) guests += anonymous(j->user);
    size_t pick = queue_.size();
    for (size_t i = 0; i < queue_.size(); i++)
        if (!anonymous(queue_[i]->user)) { pick = i; break; }
    if (pick == queue_.size() && !queue_.empty() && guests < std::max(1, parallel_ - 1)) pick = 0;
    if (pick == queue_.size()) return nullptr;
    auto job = queue_[pick];
    queue_.erase(queue_.begin() + pick);
    return job;
}

void Chats::worker() {
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock<std::mutex> g(m_);
            cv_.wait(g, [&] { return quit_ || (job = nextJob()) != nullptr; });
            if (quit_) return;
            job->started = sys::now(); job->phase = "loading model";
            active_.push_back(job);
        }
        run(job);
        cv_.notify_all();
    }
}

// The chat as the engine expects it. Attached pictures go in as image parts, text files as text.
Json Chats::engineMessages(const std::string& owner, const Json& doc) {
    const bool vision = Engine::get().info().vision;
    Json out = Json::array();
    for (auto& m : doc.get("messages").a) {
        const std::string role = m.str("role");
        if (role != "user" && role != "assistant") continue;
        std::string text = m.str("text");
        if (role == "assistant" && text.empty()) continue;
        std::vector<Json> images;
        for (auto& f : m.get("files").a) {
            const std::string rel = f.asStr(), path = sys::join(userDir(owner), rel), name = sys::fileName(path);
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
        const int limit = anonymous(job->user) ? std::max(256, Settings::get().num("anonymous_max_tokens")) : 0;
        r = eng.chat(messages, effort, limit, job->cancel, [&](const Delta& d) {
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
        if (!r.error.empty() && !r.cancelled) {
            // engine messages can hold folder names: anonymous visitors and web users get a plain sentence
            sys::log("answer failed: " + r.error);
            m["error"] = job->user == "default" ? r.error : std::string("the answer failed: try again, or ask the owner of this server");
        }
        if (r.cancelled) m["note"] = "stopped";
        else if (r.finish == "length") m["note"] = "cut off: the length limit was reached";
        if (r.tokens) { m["tokens"] = r.tokens; m["speed"] = r.tokensPerSecond; m["promptTokens"] = r.promptTokens; }
        m["seconds"] = sys::now() - job->started;
        c->doc["messages"].push(m);
        save(job->user, *c);
    }
    active_.erase(std::remove(active_.begin(), active_.end(), job), active_.end());
}
