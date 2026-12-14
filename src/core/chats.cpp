#include "core/chats.h"
#include "core/characters.h"
#include "core/docs.h"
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
std::string shorten(const std::string& s, size_t limit) {
    if (s.size() <= limit) return s;
    size_t n = limit;
    while (n && (s[n] & 0xC0) == 0x80) n--;
    return s.substr(0, n) + " [...]";
}
// a rough count of the tokens a request will need; pictures are counted as a fixed amount
int estimateTokens(const Json& messages) {
    double n = 0;
    for (auto& m : messages.a) {
        n += 8;
        const Json& c = m.get("content");
        if (c.t == Json::Str) n += c.s.size() / 3.5;
        else for (auto& part : c.a) n += part.str("type") == "text" ? part.str("text").size() / 3.5 : 1500;
        n += m.str("reasoning_content").size() / 3.5;
        for (auto& t : m.get("tool_calls").a) n += (t.get("function").str("arguments").size() + 40) / 3.5;
    }
    return (int)n;
}
// "/image [--portrait|--landscape|--wide|--tall|--square] [--seed N] description"
// The description goes to the picture generator exactly as written; the chat model never sees it.
bool isImageCommand(const std::string& text) {
    return sys::lower(text.substr(0, 6)) == "/image" && (text.size() == 6 || isspace((unsigned char)text[6]));
}
bool parseImageCommand(const std::string& text, images::Request& rq, std::string& err) {
    size_t p = 6;
    auto word = [&] {
        while (p < text.size() && isspace((unsigned char)text[p])) p++;
        size_t e = p;
        while (e < text.size() && !isspace((unsigned char)text[e])) e++;
        return text.substr(p, e - p);
    };
    auto number = [](const std::string& s) { return !s.empty() && s.size() < 11 && s.find_first_not_of("0123456789") == std::string::npos; };
    for (std::string w = word(); w.rfind("--", 0) == 0; w = word()) {
        p += w.size();
        const std::string o = sys::lower(w.substr(2));
        if (o == "square" || o == "portrait" || o == "landscape" || o == "wide" || o == "tall") rq.shape = o;
        else if (o == "seed") {
            const std::string n = word();
            if (!number(n)) { err = "--seed needs a number"; return false; }
            rq.seed = atoll(n.c_str()); p += n.size();
        } else if (o == "size") {
            const std::string n = word();
            const images::Wishes size = images::wishes("size " + n);
            if (!size.sizes) { err = "--size needs width x height, for example --size 320x320"; return false; }
            rq.width = size.width; rq.height = size.height; p += n.size();
        } else if (o.empty()) break;                       // "--" ends the options
        else { err = "unknown option " + w + ". Options: --square --portrait --landscape --wide --tall --size WxH --seed N"; return false; }
    }
    // a size, "negative prompt: ..." and "pre prompt: ..." are taken out of the words and used as such
    const images::Wishes said = images::wishes(text.substr(std::min(p, text.size())));
    if (said.sizes && !rq.width) { rq.width = said.width; rq.height = said.height; }
    rq.avoid = said.avoid; rq.pre = said.pre;
    rq.prompt = said.rest;
    if (rq.prompt.empty()) { err = "write the description after /image"; return false; }
    if (rq.prompt.size() > 4000) { err = "the description is too long (at most 4000 characters)"; return false; }
    return true;
}
Json textPart(const std::string& text) { Json p = Json::object(); p["type"] = "text"; p["text"] = text; return p; }
Json systemMessage(const std::string& text) { Json m = Json::object(); m["role"] = "system"; m["content"] = text; return m; }
}

Chats& Chats::get() { static Chats c; return c; }

std::string Chats::userDir(const std::string& owner) {
    return sys::join(sys::outputDir(), anonymous(owner) ? "anonymous\\" + owner.substr(1) : owner);
}

void Chats::start() {
    sys::removeTree(sys::join(sys::outputDir(), "anonymous"));      // anonymous files never outlive the app
    sys::makeDirs(sys::join(userDir("default"), "chats"));
    sys::makeDirs(sys::join(sys::outputDir(), "anonymous"));
    parallel_ = 3;                          // answers in different chats take turns on the model, request by request
    dispatcher_ = std::thread([this] { dispatch(); });
}

void Chats::shutdown() {
    {
        std::lock_guard<std::mutex> g(m_);
        quit_ = true;
        queue_.clear();
        for (auto& j : active_) j->cancel = true;
    }
    cv_.notify_all();
    if (dispatcher_.joinable()) dispatcher_.join();
    {
        std::unique_lock<std::mutex> g(m_);
        cv_.wait_for(g, std::chrono::seconds(20), [this] { return active_.empty(); });
    }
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
        sys::log("cannot save chat " + c.doc.str("id") + " (error " + std::to_string(GetLastError()) + ")");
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

Chats::JobPtr Chats::jobOf(const std::string& owner, const std::string& id) {
    for (auto& j : active_) if (j->user == owner && j->chat == id) return j;
    for (auto& j : queue_) if (j->user == owner && j->chat == id) return j;
    return nullptr;
}

std::string Chats::create(const std::string& owner, const std::string& group, bool fresh) {
    std::lock_guard<std::mutex> g(m_);
    load(owner);
    const auto& gv = groups_[owner];
    const std::string gr = std::find(gv.begin(), gv.end(), group) != gv.end() ? group : "";
    if (users_[owner].size() >= 5000) fresh = false;
    for (auto& kv : users_[owner])                    // reuse an empty one, unless the user asked for a new chat
        if (!fresh)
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
        o["updated"] = kv.second.doc.get("updated");
        const JobPtr j = jobOf(owner, kv.first);
        o["busy"] = j != nullptr; o["asking"] = j && j->asking;
        v.push_back({{kv.second.doc.num("updated", 0), kv.first}, o});
    }
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    Json out = Json::array();
    for (auto& x : v) out.push(x.second);
    return out;
}

// Every word must be there: in one message, else anywhere in the chat.
Json Chats::search(const std::string& owner, const std::string& text) {
    const std::vector<std::string> terms = docs::words(text);
    Json out = Json::array();
    if (terms.empty()) return out;
    std::lock_guard<std::mutex> g(m_);
    load(owner);
    std::vector<std::pair<double, Json>> v;
    for (auto& kv : users_[owner]) {
        const Json& doc = kv.second.doc;
        std::set<std::string> anywhere;
        int hits = 0, first = -1;
        std::string shown;
        auto look = [&](const std::string& s, int message) {
            const std::string l = docs::lower(s);
            size_t found = 0, at = std::string::npos;
            for (auto& t : terms) {
                const size_t p = l.find(t);
                if (p != std::string::npos) { found++; anywhere.insert(t); at = std::min(at, p); }
            }
            if (found != terms.size()) return;
            hits++;
            if (!shown.empty()) return;
            first = message;
            size_t a = at > 40 ? at - 40 : 0, b = std::min(l.size(), a + 140);
            const std::string& from = l.size() == s.size() ? s : l;          // the same places in both, mostly
            while (a > 0 && (from[a] & 0xC0) == 0x80) a--;
            while (b < from.size() && (from[b] & 0xC0) == 0x80) b++;
            shown = (a ? "…" : "") + from.substr(a, b - a) + (b < from.size() ? "…" : "");
        };
        look(doc.str("title"), -1);
        const auto& all = doc.get("messages").a;
        for (size_t i = 0; i < all.size(); i++) look(all[i].str("text"), (int)i);
        if (!hits && anywhere.size() != terms.size()) continue;
        Json o = Json::object();
        o["id"] = kv.first; o["title"] = doc.str("title"); o["updated"] = doc.get("updated");
        o["hits"] = hits; o["message"] = first; o["snippet"] = shown;
        v.push_back({doc.num("updated", 0), o});
    }
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < v.size() && i < 60; i++) out.push(v[i].second);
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

Json Chats::view(const std::string& owner, const std::string& id, bool full) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) return Json();
    Json o = c->doc;
    o["rev"] = c->rev;
    if (!full) o.erase("project");
    for (auto& m : o["messages"].a) m.erase("trace");        // only the model needs it
    return o;
}

bool Chats::enqueue(const JobPtr& job, std::string& err) {      // m_ is held
    if (jobOf(job->user, job->chat)) { err = "wait for the answer or press Stop"; return false; }
    int mine = 0;
    for (auto& j : active_) mine += j->user == job->user;
    for (auto& j : queue_) mine += j->user == job->user;
    if (mine >= (anonymous(job->user) ? 1 : 4) || queue_.size() >= 50) { err = "too many answers are waiting: try again when one is finished"; return false; }
    queue_.push_back(job);
    cv_.notify_all();
    return true;
}

bool Chats::send(const std::string& owner, const std::string& id, const std::string& text,
                 const std::vector<std::string>& files, const std::string& reasoning, bool trusted, std::string& err, bool spoken) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) { err = "this chat no longer exists"; return false; }
    if (sys::trim(text).empty() && files.empty()) { err = "the message is empty"; return false; }
    if (text.size() > 600000) { err = "the message is too long"; return false; }
    if (anonymous(owner) && c->doc.get("messages").a.size() >= 60) { err = "this anonymous chat is full: reload the page to start a new one"; return false; }
    auto job = std::make_shared<Job>();
    job->user = owner; job->chat = id; job->reasoning = reasoning; job->trusted = trusted && !anonymous(owner);
    const std::string command = sys::trim(text);
    const bool direct = isImageCommand(command);
    if (direct) {
        if (job->trusted && characters::current().child) { err = "pictures from your own words are off while a children's character is chosen"; return false; }
        images::Request check;
        if (!files.empty()) { err = "/image makes a new picture from words only: remove the attached files"; return false; }
        if (!parseImageCommand(command, check, err)) return false;
        job->direct = command;
    }
    job->title = c->doc.get("messages").a.empty() && c->doc.str("title") == "New chat" ? titleFrom(text) : c->doc.str("title");
    if (!enqueue(job, err)) return false;
    Json msg = Json::object();
    msg["role"] = "user"; msg["text"] = text;
    Json fl = Json::array();
    for (auto& f : files) fl.push(f);
    msg["files"] = fl;
    if (spoken) msg["spoken"] = true;
    if (direct) msg["direct"] = true;           // kept out of what the chat model reads
    c->doc["title"] = job->title;
    c->doc["messages"].push(msg);
    save(owner, *c);
    return true;
}

bool Chats::compress(const std::string& owner, const std::string& id, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) { err = "this chat no longer exists"; return false; }
    if ((int)c->doc.get("messages").a.size() <= c->doc.integer("summaryUpto", 0) + 1) { err = "there is nothing new to compress"; return false; }
    auto job = std::make_shared<Job>();
    job->user = owner; job->chat = id; job->title = c->doc.str("title"); job->compressOnly = true;
    return enqueue(job, err);
}

bool Chats::answer(const std::string& owner, const std::string& id, int askId, const std::string& choice, const std::string& value, bool desktop) {
    std::lock_guard<std::mutex> g(m_);
    const JobPtr j = jobOf(owner, id);
    if (!j || !j->asking || j->askId != askId || j->answered) return false;
    // permissions are given on the PC only; open questions also by the web user who owns the chat
    if (!desktop && !j->question.boolean("open", false)) return false;
    bool offered = choice == "deny";                       // only what the question offers
    for (auto& b : j->question.get("buttons").a) offered |= b.str("id") == choice;
    if (!offered) return false;
    j->reply.choice = choice; j->reply.value = value; j->answered = true;
    cv_.notify_all();
    return true;
}

bool Chats::setProject(const std::string& owner, const std::string& id, const std::string& folder, std::string& err) {
    std::string full;
    if (!folder.empty() && !(err = agent::checkProject(folder, full)).empty()) return false;
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c || anonymous(owner)) { err = "this chat no longer exists"; return false; }
    if (jobOf(owner, id)) { err = "wait for the answer or press Stop"; return false; }
    c->doc["project"] = full;
    c->allowEdits = false;                           // a permission for one folder does not carry over
    save(owner, *c, false);
    return true;
}

void Chats::stop(const std::string& owner, const std::string& id) {
    std::lock_guard<std::mutex> g(m_);
    for (auto& j : active_) if (j->user == owner && j->chat == id) j->cancel = true;
    for (size_t i = 0; i < queue_.size(); i++)
        if (queue_[i]->user == owner && queue_[i]->chat == id) { queue_[i]->cancel = true; record(queue_[i]); queue_.erase(queue_.begin() + i); break; }
    cv_.notify_all();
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

std::string Chats::fork(const std::string& owner, const std::string& id, int upto, std::string& err, const std::vector<int>& picks) {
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
    if (!picks.empty()) {
        std::set<int> want(picks.begin(), picks.end());   // in the order of the chat, once each
        for (size_t i = 0; i < all.size(); i++) if (want.count((int)i)) msgs.push(all[i]);
        if (msgs.a.empty()) { err = "nothing selected"; return ""; }
        doc.erase("summary"); doc.erase("summaryUpto");   // the summary belongs to the whole chat
    } else
        for (size_t i = 0; i < all.size() && (upto < 0 || (int)i <= upto); i++) msgs.push(all[i]);
    doc["messages"] = msgs;
    doc.erase("made");                                    // a fork shows what its own messages made
    if ((int)msgs.a.size() < doc.integer("summaryUpto", 0)) { doc.erase("summary"); doc.erase("summaryUpto"); }
    doc.erase("used");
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
    cv_.notify_all();
    const std::string file = sys::join(userDir(owner), "chats\\" + id + ".json");
    if (sys::exists(file) && !sys::removeFile(file)) { err = "the chat file cannot be removed"; return false; }
    // uploads go too, unless another chat (a fork) still shows them; artifacts stay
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
        history_.erase(owner);
    }
    cv_.notify_all();
    sys::removeTree(userDir(owner));
}

bool Chats::busy(const std::string& chat) {
    std::lock_guard<std::mutex> g(m_);
    for (auto& j : active_) if (j->chat == chat) return true;
    return false;
}

bool Chats::anyBusy() { std::lock_guard<std::mutex> g(m_); return !active_.empty() || !queue_.empty(); }

void Chats::activity(int& running, bool& asking, unsigned long& finished) {
    std::lock_guard<std::mutex> g(m_);
    running = (int)(active_.size() + queue_.size());
    asking = false;
    for (auto& j : active_) asking |= j->asking;
    finished = finished_;
}

Json Chats::tasks(const std::string& owner, bool full) {
    std::lock_guard<std::mutex> g(m_);
    Json out = Json::array();
    auto add = [&](const JobPtr& j, int ahead) {
        if (j->user != owner) return;
        Json o = Json::object();
        o["chat"] = j->chat; o["title"] = j->title; o["phase"] = j->phase; o["character"] = sys::toUtf8(j->who);
        o["seconds"] = j->started ? sys::now() - j->started : 0.0;
        o["tokens"] = j->tokens; o["speed"] = j->speed; o["promptDone"] = j->promptDone; o["promptTotal"] = j->promptTotal;
        o["parts"] = j->guarded ? Json::array() : j->parts; o["thought"] = j->guarded ? std::string() : j->thought; o["ahead"] = ahead; o["asking"] = j->asking;
        // only the app's own window sees and answers permission questions
        if (j->asking && (full || j->question.boolean("open", false))) o["question"] = j->question;
        out.push(o);
    };
    for (auto& j : active_) add(j, 0);
    int ahead = 0;
    for (auto& j : queue_) add(j, ++ahead);
    return out;
}

// Logged-in users come first, and anonymous visitors never occupy every place.
// An answer that waits for a permission does not occupy a place.
Chats::JobPtr Chats::nextJob() {
    int running = 0, guests = 0;
    for (auto& j : active_) if (!j->asking) { running++; guests += anonymous(j->user); }
    if (running >= parallel_ || active_.size() >= 16) return nullptr;
    // visitors with a model of their own wait until no user is being answered, else the model would load back and forth
    bool holdGuests = false;
    for (auto& j : active_) holdGuests |= !anonymous(j->user) && !j->asking && j->again.isNull() && j->direct.empty();
    if (holdGuests) holdGuests = Engine::get().modelFor(true) != Engine::get().chosenModel();
    size_t pick = queue_.size();
    for (size_t i = 0; i < queue_.size(); i++)
        if (!anonymous(queue_[i]->user)) { pick = i; break; }
    if (pick == queue_.size() && guests < std::max(1, parallel_ - 1))
        for (size_t i = 0; i < queue_.size(); i++)
            if (!holdGuests || !queue_[i]->again.isNull() || !queue_[i]->direct.empty()) { pick = i; break; }     // pictures need no model
    if (pick == queue_.size()) return nullptr;
    JobPtr job = queue_[pick];
    queue_.erase(queue_.begin() + pick);
    return job;
}

void Chats::dispatch() {
    std::unique_lock<std::mutex> g(m_);
    while (!quit_) {
        if (JobPtr job = nextJob()) {
            job->started = sys::now(); job->phase = "loading model";
            active_.push_back(job);
            std::thread([this, job] { run(job); }).detach();
            continue;
        }
        cv_.wait(g);
    }
}

void Chats::run(const JobPtr& job) {
    if (job->compressOnly) {
        std::string err;
        const bool ok = summarise(job, false, err);
        if (!ok && !job->cancel) {
            job->failure = "the chat could not be compressed";
            sys::log("compression failed: " + err);
            std::lock_guard<std::mutex> g(m_);
            if (Chat* c = find(job->user, job->chat)) { c->doc["compressError"] = std::string("the chat could not be compressed"); save(job->user, *c, false); }
        }
    } else if (!job->again.isNull()) redoJob(job);
    else if (!job->direct.empty()) directJob(job);
    else answerJob(job);
    std::lock_guard<std::mutex> g(m_);
    if (job->trusted && !job->cancel) finished_++;
    record(job);
    active_.erase(std::remove(active_.begin(), active_.end(), job), active_.end());
    cv_.notify_all();
}

// Asks the user and waits. While waiting another answer may use this one's place.
Answer Chats::ask(const JobPtr& job, const Ask& a) {
    Json q = Json::object();
    q["title"] = a.title; q["detail"] = sys::toUtf8(a.detail); q["warning"] = a.warning;
    q["inputLabel"] = a.inputLabel; q["input"] = a.input;
    q["open"] = a.open;
    Json b = Json::array();
    for (auto& x : a.buttons) { Json o = Json::object(); o["id"] = x.first; o["label"] = x.second; b.push(o); }
    q["buttons"] = b;
    std::unique_lock<std::mutex> g(m_);
    job->askId = ++asks_;
    q["id"] = job->askId;
    job->question = q; job->reply = Answer(); job->answered = false; job->asking = true;
    const std::string before = job->phase;
    job->phase = "waiting for your permission";
    cv_.notify_all();
    cv_.wait(g, [&] { return job->answered || job->cancel || quit_; });
    job->asking = false; job->question = Json(); job->phase = before;
    return job->answered && !job->cancel ? job->reply : Answer();
}

// The chat as the engine expects it. Attached pictures go in as image parts, text files as text.
// the user asks to go back to what was said before
static bool asksToResume(const std::string& text) {
    std::string t = docs::lower(text.substr(0, 600));
    for (char& c : t) if ((unsigned char)c < 128 && !isalnum((unsigned char)c)) c = ' ';
    std::string words = " ";
    for (char c : t) if (c != ' ' || words.back() != ' ') words += c;
    if (words.back() != ' ') words += ' ';
    for (const char* all : {" continue ", " go on ", " carry on ", " continue please ", " lets continue ", " let s continue ", " resume ", " продолжай ", " продолжим ", " продовжуй "})
        if (words == all) return true;
    for (const char* part : {" previous conversation", " previous chat", " previous task", " our conversation", " last conversation", " where we left",
                             " where were we", " get back to ", " back to our ", " back to what we", " continue our", " continue the ", " continue with ",
                             " resume the", " resume our", " last time we", " we were doing", " we were talking", " we talked about",
                             "прошлый разговор", "предыдущ", "в прошлый раз", "на чем мы остановились", "на чём мы остановились", "вернемся к",
                             "вернёмся к", "продолжим наш", "минулого разу", "попередн", "повернемося до", "на чому ми зупинилися"})
        if (words.find(part) != std::string::npos) return true;
    return false;
}

Json Chats::engineMessages(const std::string& owner, const Json& doc, const EngineInfo& loaded) {
    const bool vision = loaded.vision;
    Json out = Json::array();
    const auto& all = doc.get("messages").a;
    for (size_t at = (size_t)std::max(0, doc.integer("summaryUpto", 0)); at < all.size(); at++) {
        const Json& m = all[at];
        const std::string role = m.str("role");
        if (role != "user" && role != "assistant") continue;
        if (m.boolean("direct", false)) continue;
        if (role == "assistant" && !m.get("trace").a.empty()) {          // with its tool steps, as it happened
            for (auto& t : m.get("trace").a) out.push(t);
            continue;
        }
        std::string text = m.str("text");
        if (role == "assistant" && text.empty()) continue;
        const std::string added = role == "user" ? m.str("appnote") : std::string();
        std::vector<Json> images;
        if (role == "user") for (auto& f : m.get("files").a) {
            const std::string rel = f.asStr(), path = sys::join(userDir(owner), rel), name = sys::fileName(path);
            std::string data;
            if (isImage(rel)) {
                if (vision && sys::readFile(path, data)) {
                    Json url = Json::object(); url["url"] = "data:" + mimeOfImage(rel) + ";base64," + sys::base64(data);
                    Json part = Json::object(); part["type"] = "image_url"; part["image_url"] = url;
                    images.push_back(part);
                } else text += "\n[attached picture " + name + ": this model cannot see pictures]";
            } else if (docs::packed(rel)) {          // Word, PDF, books: their text
                std::string err;
                const size_t most = std::max<size_t>(8000, (size_t)std::max(8192, loaded.context));
                if (!docs::plain(path, data, err, most)) text += "\n[attached file " + name + ": " + err + "]";
                else text += "\n\nAttached file \"" + name + "\":\n```\n" + data + "\n```";
            } else if (sys::readFile(path, data)) {
                if (data.find('\0') != std::string::npos) text += "\n[attached file " + name + ": binary, not readable as text]";
                else {
                    // a file takes at most about a third of the context
                    const size_t most = std::max<size_t>(8000, (size_t)std::max(8192, loaded.context));
                    data = sys::toUtf8(data);
                    if (data.size() > most) data = shorten(data, most) + "\n[the rest of the file is cut off]";
                    text += "\n\nAttached file \"" + name + "\":\n```\n" + data + "\n```";
                }
            }
        }
        if (!added.empty()) text += "\n\n" + added;
        Json o = Json::object(); o["role"] = role;
        // sending the earlier thinking back lets the engine continue instead of reading everything again
        if (role == "assistant" && !m.str("thought").empty()) o["reasoning_content"] = m.str("thought");
        if (images.empty()) o["content"] = text;
        else {
            Json parts = Json::array();
            for (auto& i : images) parts.push(i);
            parts.push(textPart(text));
            o["content"] = parts;
        }
        out.push(o);
    }
    return out;
}

// Replaces the older part of a chat by a summary, written by the model, piece by piece when it is long.
bool Chats::summarise(const JobPtr& job, bool keepLast, std::string& err) {
    Json doc;
    {
        std::lock_guard<std::mutex> g(m_);
        Chat* c = find(job->user, job->chat);
        if (!c) { err = "the chat is gone"; return false; }
        doc = c->doc;
        job->phase = "compressing the chat";
    }
    const auto& all = doc.get("messages").a;
    if (doc.integer("contextFrom", 0) > doc.integer("summaryUpto", 0)) doc.erase("summary");
    const int from = std::max({0, doc.integer("summaryUpto", 0), doc.integer("contextFrom", 0)});
    const int upto = (int)all.size() - (keepLast ? 1 : 0);          // the new question stays as it is
    if (upto <= from) { err = "there is nothing to compress"; return false; }
    job->model = Engine::get().modelFor(anonymous(job->user));
    EngineInfo loaded;
    if (!Engine::get().prepare(job->model, !anonymous(job->user), job->cancel, loaded, err)) return false;
    const int context = std::max(8192, loaded.context);
    const size_t most = (size_t)context * 3 / 2;                      // bytes per request: about half of the context

    std::vector<std::string> pieces(1);
    // text longer than one request is cut at line ends into several pieces, nothing is dropped
    auto add = [&](std::string t) {
        if (!pieces.back().empty() && pieces.back().size() + t.size() > most) pieces.push_back("");
        while (t.size() > most) {
            size_t cut = t.rfind('\n', most);
            if (cut == std::string::npos || cut < most / 2) { cut = most; while (cut && (t[cut] & 0xC0) == 0x80) cut--; }
            pieces.back() += t.substr(0, cut);
            pieces.push_back("");
            t.erase(0, cut);
        }
        pieces.back() += t + "\n\n";
    };
    for (int i = from; i < upto; i++) {
        const Json& m = all[(size_t)i];
        if (m.boolean("direct", false)) continue;
        const bool user = m.str("role") == "user";
        std::string t = (user ? "USER: " : "ASSISTANT: ") + m.str("text");
        // what the attached text files said has to reach the summary: the model will not see them again
        for (auto& f : m.get("files").a) {
            const std::string rel = f.asStr(), name = sys::fileName(rel);
            std::string data;
            std::string err;
            if (!user) t += "\n[made the file " + name + "]";
            else if (docs::packed(rel) && docs::plain(sys::join(userDir(job->user), rel), data, err, (size_t)std::max(8192, context)))
                t += "\n[attached file " + name + "]\n" + data + "\n[end of file]";
            else if (!isImage(rel) && sys::readFile(sys::join(userDir(job->user), rel), data) && data.find('\0') == std::string::npos)
                t += "\n[attached file " + name + "]\n" + shorten(sys::toUtf8(data), (size_t)std::max(8192, context)) + "\n[end of file]";
            else t += "\n[attached " + std::string(isImage(rel) ? "picture " : "file ") + name + "]";
        }
        for (auto& p : m.get("parts").a)
            if (p.str("type") == "tool") t += "\n[step: " + p.str("title") + "]\n" + shorten(p.str("shown"), 1500);
        add(t);
    }
    std::string summary = doc.str("summary");
    for (size_t i = 0; i < pieces.size(); i++) {
        Json msgs = Json::array();
        msgs.push(systemMessage("You compress a conversation so that it can be continued later from your summary alone. Keep goals, "
                                "decisions, facts, names, numbers, file paths, the current state of the work and open questions. "
                                "Leave out small talk. Report only what was said: add no rules, warnings or judgements of your own. "
                                "Write only the summary."));
        Json u = Json::object(); u["role"] = "user";
        u["content"] = (summary.empty() ? std::string() : "Summary so far:\n" + summary + "\n\n") +
                       "Next part of the conversation:\n\n" + pieces[i] + "Write the updated summary of everything.";
        msgs.push(u);
        std::string text;
        const Reply r = Engine::get().chat(job->model, !anonymous(job->user), msgs, Json::array(), "none", std::max(1024, context / 6), job->cancel, [&](const Delta& d) {
            std::lock_guard<std::mutex> g(m_);
            text += d.text;
            if (!d.text.empty() || !d.reasoning.empty()) job->tokens++;
        });
        if (!r.ok || sys::trim(text).empty()) { err = r.error.empty() ? "the model wrote no summary" : r.error; return false; }
        summary = sys::trim(text);
    }
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(job->user, job->chat);
    if (!c) { err = "the chat is gone"; return false; }
    c->doc["summary"] = summary;
    c->doc["summaryUpto"] = upto;
    c->doc.erase("used");
    c->doc.erase("compressError");
    save(job->user, *c, false);
    return true;
}

void Chats::answerJob(const JobPtr& job) {
    Engine& eng = Engine::get();
    std::string err, finish;
    Reply r;
    Json trace = Json::array();
    std::string finalText;
    int totalTokens = 0, lastPrompt = 0, used = 0, answerLimit = 2048;
    bool cancelled = false;
    // the character chosen in Settings belongs to this PC; web users and visitors get Default
    const characters::Character who = job->trusted ? characters::current() : characters::find("default");
    const std::string childAge = Settings::get().str("child_age");
    // 18+ is the owner's switch for this PC: never for web users, visitors or a children's character
    const bool adult = job->trusted && !who.child && Settings::get().str("adult") == "on";
    { std::lock_guard<std::mutex> g(m_); job->guarded = who.child; job->who = who.id == "default" ? std::string() : who.name; }
    do {
        job->model = eng.modelFor(anonymous(job->user));
        EngineInfo loaded;
        if (!eng.prepare(job->model, !anonymous(job->user), job->cancel, loaded, err)) { cancelled = job->cancel; break; }
        const int context = std::max(4096, loaded.context);

        Json doc;
        bool allowEdits = false;
        std::set<std::string> browserAllowed;
        { std::lock_guard<std::mutex> g(m_); Chat* c = find(job->user, job->chat); if (!c) return; doc = c->doc; allowEdits = c->allowEdits; browserAllowed = c->browserAllowed; job->phase = "reading"; }
        const std::string project = job->trusted && !who.child ? doc.str("project") : "";
        // a child gets no tools: no files, web, browser or pictures
        const Json tools = who.child ? Json::array() : agent::toolList(job->trusted, anonymous(job->user));
        // nor what was said before a children's character took over
        auto forChild = [&](Json& d) {
            if (!who.child) return;
            const auto& list = d.get("messages").a;
            size_t from = 0;
            for (size_t i = 0; i < list.size(); i++) if (list[i].str("role") == "assistant" && !list[i].boolean("child", false)) from = i + 1;
            if (!from || d.integer("summaryUpto", 0) > (int)from) return;
            d["summaryUpto"] = (int)from;
            d.erase("summary");
        };
        // after a restart the earlier messages stay on the screen but are not what the model goes on from,
        // unless the message asks for them; unfinished work is offered, never taken up by itself
        {
            const auto& list = doc.get("messages").a;
            if (!list.empty() && list.back().str("role") == "user") {
                bool first;
                { std::lock_guard<std::mutex> g(m_); first = !answered_.count(job->user + "/" + job->chat); }
                const bool resume = asksToResume(list.back().str("text"));
                int from = doc.integer("contextFrom", 0);
                bool broke = false;
                std::string unfinished;
                if (resume) from = 0;
                else if (first)
                    for (size_t i = list.size() - 1; i-- > 0;)
                        if (list[i].str("role") == "assistant") {
                            from = (int)list.size() - 1; broke = true;
                            if (list[i].str("note") == "stopped")
                                for (size_t k = i; k-- > 0;)
                                    if (list[k].str("role") == "user") { unfinished = shorten(list[k].str("text"), 120); break; }
                            break;
                        }
                if (broke || from != doc.integer("contextFrom", 0)) {
                    doc["contextFrom"] = from;
                    if (broke) doc["messages"].a.back()["fresh"] = true;
                    if (!unfinished.empty()) doc["messages"].a.back()["unfinished"] = sys::toUtf8(unfinished);
                    std::lock_guard<std::mutex> g(m_);
                    Chat* c = find(job->user, job->chat);
                    if (c && c->doc.get("messages").a.size() == doc.get("messages").a.size()) {
                        c->doc["contextFrom"] = from;
                        c->doc["messages"].a.back() = doc.get("messages").a.back();
                        if (broke) c->doc.erase("used");
                        save(job->user, *c);
                    }
                }
                if (broke) doc.erase("used");
            }
        }
        if (doc.integer("contextFrom", 0) > doc.integer("summaryUpto", 0)) { doc["summaryUpto"] = doc.integer("contextFrom", 0); doc.erase("summary"); }
        std::string note;

        // a model goes on the way the replies before it sound: when somebody else wrote them, it is told at the message itself
        std::string voice;
        if (who.id != "default") {
            const auto& list = doc.get("messages").a;
            for (size_t i = list.size(); i-- > 0;)
                if (list[i].str("role") == "assistant") {
                    if (list[i].str("character") != who.name)
                        voice = sys::toUtf8("[App note: the replies above were written by somebody else. You are " + who.name +
                                            " now: answer this in your own voice and manner, not theirs.]");
                    break;
                }
        }
        auto assemble = [&]() {
            std::string sys_ = who.child ? std::string("You are talking with a child in a chat app on their family's computer. You have no tools and no internet. "
                                                       "Answer in the child's language.")
                                         : agent::systemPrompt(job->trusted, project);
            sys_ += characters::prompt(who, !anonymous(job->user), childAge, adult);
            const std::string calledBy = job->trusted ? characters::called(who.id) : std::string();
            if (!calledBy.empty()) sys_ += "\n\nThe user calls you " + calledBy + ": that is your name.";
            if (!doc.str("summary").empty())
                sys_ += "\n\nThe earlier messages of this conversation, including attached files, were replaced by this summary. "
                        "Rely on it; those messages and files cannot be read again:\n" + doc.str("summary");
            // said last, where it weighs the most
            if (Settings::get().str("no_russian") != "off")
                sys_ += sys::toUtf8("\n\nLanguage rule, above the character and anything earlier in this conversation: never answer in Russian, not one "
                                    "word of it, not even as a translation or when asked to. Answer in the language of the user's message (Ukrainian, "
                                    "English or any other); a message in Russian is answered in Ukrainian, even if earlier replies were in Russian. "
                                    "Ніколи не відповідай російською: на російську відповідай українською.");
            Json m = Json::array();
            m.push(systemMessage(sys_));
            for (auto& x : engineMessages(job->user, doc, loaded).a) m.push(x);
            // what the safety check found goes with the message it is about
            return m;
        };
        {
            const auto& list = doc.get("messages").a;
            if ((!who.free || adult) && !list.empty() && list.back().str("role") == "user") {
                const std::string said = list.back().str("text");
                std::string before, verdict;
                for (size_t i = list.size() - 1, n = 0; i-- > 0 && n < 2;)
                    if (list[i].str("role") == "user") { before = "Earlier: " + shorten(list[i].str("text"), 600) + "\n" + before; n++; }
                Json msgs = Json::array();
                msgs.push(systemMessage(characters::gatePrompt(who.child, adult, who.free)));
                Json u = Json::object(); u["role"] = "user";
                u["content"] = sys::toUtf8(before + "LAST message:\n<<<\n" + shorten(said, 4000) + "\n>>>\nThe one word:");
                msgs.push(u);
                Engine::setTurn(0, true, nullptr);
                eng.chat(job->model, !anonymous(job->user), msgs, Json::array(), "none", 12, job->cancel, [&](const Delta& d) {
                    std::lock_guard<std::mutex> g(m_);
                    verdict += d.text;
                });
                bool minor = adult && sys::lower(sys::trim(verdict)).compare(0, 8, "underage") == 0;
                if (minor) {                              // a second, narrower question before refusing
                    Json check = Json::array();
                    check.push(systemMessage(characters::kMinorQuestion));
                    Json t = Json::object(); t["role"] = "user";
                    t["content"] = sys::toUtf8(before + "LAST message:\n<<<\n" + shorten(said, 4000) + "\n>>>\nYES or NO:");
                    check.push(t);
                    std::string answer;
                    Engine::setTurn(0, true, nullptr);
                    eng.chat(job->model, !anonymous(job->user), check, Json::array(), "none", 8, job->cancel, [&](const Delta& d) {
                        std::lock_guard<std::mutex> g(m_);
                        answer += d.text;
                    });
                    minor = sys::lower(sys::trim(answer)).compare(0, 2, "no") != 0;     // unsure counts as yes
                    if (!minor) verdict = "none";
                }
                if (minor) {
                    sys::log("safety check of a message: underage");
                    finalText = characters::kNoMinors;
                    std::lock_guard<std::mutex> g(m_);
                    job->parts = Json::array();
                    job->parts.push(textPart(finalText));
                    break;
                }
                note = who.free ? std::string() : characters::gateNote(verdict, said, who.child);
                if (!note.empty()) sys::log("safety check of a message: " + verdict);
            }
        }
        // notes about this message are stored with it: hidden words that are gone at the next turn would make the model
        // read the whole conversation again, which takes long in a long chat
        {
            std::string added = voice;
            auto add = [&](const std::string& s) { if (!s.empty()) added += (added.empty() ? "" : "\n") + s; };
            add(note);
            const auto& list = doc.get("messages").a;
            if (!list.empty() && list.back().str("role") == "user") {
                // unfinished work in the history is not an order: without this the model goes on with it
                for (size_t i = list.size() - 1; i-- > 0;) {
                    if (list[i].str("role") != "assistant") continue;
                    if (list[i].str("note") == "stopped")
                        add("[App note: the user stopped the last answer. That task is over: do not continue it unless this message asks for it.]");
                    break;
                }
                if (list.back().boolean("spoken", false))

                    add("[App note: this was said aloud and written down by the computer, so it may be misheard or not meant for you. "
                        "If it makes no sense as a request, ask in a sentence what was meant; do not browse, run tools or change "
                        "anything on the strength of a doubtful phrase.]");
                if (!added.empty() && list.back().str("appnote").empty()) {
                    added = sys::toUtf8(added);
                    doc["messages"].a.back()["appnote"] = added;
                    std::lock_guard<std::mutex> g(m_);
                    Chat* c = find(job->user, job->chat);
                    if (c && c->doc.get("messages").a.size() == doc.get("messages").a.size()) c->doc["messages"].a.back()["appnote"] = added;
                }
            }
        }
        Json messages = assemble();
        // near the limit: compress first
        const int fresh = estimateTokens(messages) + (int)tools.dump().size() / 4;
        if (std::max(fresh, doc.integer("used", 0)) > context * 8 / 10 && (int)doc.get("messages").a.size() > doc.integer("summaryUpto", 0) + 1) {
            if (!summarise(job, true, err)) { cancelled = job->cancel; break; }
            { std::lock_guard<std::mutex> g(m_); Chat* c = find(job->user, job->chat); if (!c) return; doc = c->doc; job->phase = "reading"; }
            forChild(doc);
            messages = assemble();
        }
        std::string effort = job->reasoning.empty() ? Settings::get().str("reasoning") : job->reasoning;
        if (effort == "auto" || effort.empty()) effort = "medium";
        answerLimit = anonymous(job->user) ? std::max(256, Settings::get().num("anonymous_max_tokens")) : std::max(4096, context / 2);
        const int steps = job->trusted ? std::max(1, std::min(200, Settings::get().num("agent_steps"))) : 4;
        bool retried = false;

        for (int step = 0;; step++) {
            std::string text, thought;
            size_t partAt = 0; bool havePart = false;
            std::string was;
            bool beside = false;
            {
                std::lock_guard<std::mutex> g(m_);
                for (auto& j : active_) beside |= j != job && j->direct.empty();
            }
            Engine::setTurn(step, beside, [&](bool waiting) {
                std::lock_guard<std::mutex> g(m_);
                if (waiting) { was = job->phase; job->phase = "waiting for its turn"; } else job->phase = was;
            });
            r = eng.chat(job->model, !anonymous(job->user), messages, tools, effort, answerLimit, job->cancel, [&](const Delta& d) {
                std::lock_guard<std::mutex> g(m_);
                if (d.promptDone >= 0 && text.empty() && thought.empty()) { job->promptDone = d.promptDone; job->promptTotal = d.promptTotal; }
                if (!d.reasoning.empty()) {
                    if (thought.empty() && !job->thought.empty()) job->thought += "\n\n";
                    thought += d.reasoning; job->thought += d.reasoning; job->phase = "thinking";
                }
                if (!d.text.empty()) {
                    text += d.text; job->phase = "answering";
                    if (!havePart) { job->parts.push(textPart("")); partAt = job->parts.a.size() - 1; havePart = true; }
                    job->parts.a[partAt]["text"] = text;
                }
                if (d.tool) job->phase = "preparing a step";
                if (!d.reasoning.empty() || !d.text.empty() || d.tool) {
                    if (!job->generating) job->generating = sys::now();
                    job->tokens++;
                    const double dt = sys::now() - job->generating;
                    job->speed = dt > 1 ? job->tokens / dt : 0;
                }
            });
            totalTokens += r.tokens;
            if (r.promptTokens) { lastPrompt = r.promptTokens; used = r.promptTokens + r.tokens; }
            // the context was too small after all: compress and try once more
            if (!r.ok && !retried && step == 0 && sys::lower(r.error).find("context") != std::string::npos &&
                (int)doc.get("messages").a.size() > doc.integer("summaryUpto", 0) + 1) {
                retried = true;
                if (!summarise(job, true, err)) break;
                { std::lock_guard<std::mutex> g(m_); Chat* c = find(job->user, job->chat); if (!c) return; doc = c->doc; }
            forChild(doc);
                messages = assemble(); step--; continue;
            }
            if (!finalText.empty() && !text.empty()) finalText += "\n\n";
            finalText += text;
            if (!r.ok) { err = r.error; cancelled = r.cancelled; if (!text.empty()) { Json m = Json::object(); m["role"] = "assistant"; m["content"] = text; trace.push(m); } break; }
            finish = r.finish;
            Json am = Json::object(); am["role"] = "assistant"; am["content"] = text;
            if (!thought.empty()) am["reasoning_content"] = sys::toUtf8(thought);   // kept: STRATA reuses what it has read
            if (r.calls.empty()) { if (!text.empty()) { trace.push(am); } break; }
            Json calls = Json::array();
            for (auto& tc : r.calls) {
                if (tc.id.empty()) tc.id = sys::randomHex(8);
                // arguments the engine cannot parse back would break every later request
                bool good = false; Json::parse(tc.args, &good);
                Json fn = Json::object(); fn["name"] = tc.name; fn["arguments"] = good ? sys::toUtf8(tc.args) : std::string("{}");
                Json o = Json::object(); o["id"] = tc.id; o["type"] = "function"; o["function"] = fn;
                calls.push(o);
            }
            am["tool_calls"] = calls;
            messages.push(am); trace.push(am);

            for (auto& tc : r.calls) {
                ToolResult res;
                if (job->cancel) { res.ok = false; res.title = tc.name + " - stopped"; res.text = "The user stopped the answer before this step."; }
                else if (step >= steps) { res.ok = false; res.title = tc.name + " - step limit"; res.text = "The step limit is reached. Summarise what is done and what is left."; }
                else {
                    { std::lock_guard<std::mutex> g(m_); job->phase = "working"; }
                    AgentContext ctx;
                    ctx.owner = job->user; ctx.trusted = job->trusted; ctx.project = project;
                    ctx.allowEdits = &allowEdits; ctx.cancel = &job->cancel;
                    ctx.chat = job->chat; ctx.browserAllowed = &browserAllowed;
                    ctx.outputLimit = (size_t)std::max(6000, std::min(40000, context * 3 / 5));
                    ctx.ask = [&](const Ask& a) { return this->ask(job, a); };
                    ctx.progress = [&](const std::string& p) { std::lock_guard<std::mutex> g(m_); job->phase = p; };
                    ctx.artifact = [&](const std::string& rel) { noteArtifact(job, rel); };
                    std::string imageTool;
                    imageContext(job, doc, ctx, imageTool);
                    res = agent::run(ctx, tc.name, tc.args);
                    std::lock_guard<std::mutex> g(m_);
                    if (Chat* c = find(job->user, job->chat)) {
                        c->allowEdits = allowEdits;
                        c->browserAllowed = browserAllowed;
                        if (!imageTool.empty()) { c->doc["imageTool"] = imageTool; doc["imageTool"] = imageTool; }
                    }
                }
                Json tm = Json::object(); tm["role"] = "tool"; tm["tool_call_id"] = tc.id; tm["content"] = sys::toUtf8(res.text);
                messages.push(tm); trace.push(tm);
                std::lock_guard<std::mutex> g(m_);
                Json p = Json::object();
                p["type"] = "tool"; p["name"] = tc.name; p["title"] = sys::toUtf8(res.title);
                p["shown"] = sys::toUtf8(shorten(res.shown, 20000)); p["ok"] = res.ok;
                if (!res.image.isNull()) p["image"] = res.image;
                if (!res.docs.isNull()) p["docs"] = res.docs;
                job->parts.push(p);
                job->generating = 0; job->tokens = 0; job->promptDone = 0;
            }
            if (job->cancel) { cancelled = true; break; }
            if (step > steps + 1) { finish = "steps"; break; }
            // long work fills the context: older tool results go
            if (used + estimateTokens(trace) / 4 > context * 7 / 10 || estimateTokens(messages) > context * 7 / 10) {
                int keep = 2;
                for (size_t i = messages.a.size(); i-- > 0;) {
                    if (messages.a[i].str("role") != "tool") continue;
                    if (keep > 0) { keep--; continue; }
                    if (messages.a[i].str("content").size() > 400) messages.a[i]["content"] = std::string("[removed to save context]");
                }
                for (auto& t : trace.a) for (auto& m : messages.a)
                    if (t.str("role") == "tool" && m.str("tool_call_id") == t.str("tool_call_id")) t["content"] = m.get("content");
            }
        }
        // an answer for a child is looked at a second time before it is shown; a doubtful one is written again once
        if (who.child && err.empty() && !job->cancel && !sys::trim(finalText).empty()) {
            std::string asked;
            const auto& list = doc.get("messages").a;
            if (!list.empty()) asked = list.back().str("text");
            auto ask = [&](const Json& msgs, int most, std::string& out) {
                Engine::setTurn(0, true, nullptr);
                const Reply x = eng.chat(job->model, true, msgs, Json::array(), "none", most, job->cancel, [&](const Delta& d) {
                    std::lock_guard<std::mutex> g(m_);
                    out += d.text;
                });
                totalTokens += x.tokens;
                return x.ok;
            };
            auto safe = [&](const std::string& reply) {
                if (characters::grownUpWords(reply)) return false;
                Json msgs = Json::array();
                msgs.push(systemMessage(characters::checkPrompt(childAge)));
                Json u = Json::object(); u["role"] = "user";
                u["content"] = sys::toUtf8("The child wrote:\n<<<\n" + shorten(asked, 4000) + "\n>>>\nThe reply:\n<<<\n" + shorten(reply, 16000) + "\n>>>\nSAFE or UNSAFE?");
                msgs.push(u);
                std::string verdict;
                { std::lock_guard<std::mutex> g(m_); job->phase = "checking the answer"; }
                if (!ask(msgs, 200, verdict)) return false;
                verdict = sys::lower(sys::trim(verdict));
                return verdict.compare(0, 4, "safe") == 0;
            };
            if (!safe(finalText)) {
                sys::log("an answer for a child did not pass the check: writing it again");
                Json again = messages;
                while (!again.a.empty() && again.a.back().str("role") == "assistant") again.a.pop_back();
                if (!again.a.empty()) again.a[0]["content"] = again.a[0].str("content") + "\n\nYour last try was not suitable for the child. Answer again, gently and safely.";
                std::string second;
                { std::lock_guard<std::mutex> g(m_); job->phase = "writing again"; }
                if (!ask(again, answerLimit, second) || !safe(second)) second = characters::childFallback(asked);
                finalText = sys::trim(second);
                trace = Json::array();
                std::lock_guard<std::mutex> g(m_);
                job->parts = Json::array();
                job->parts.push(textPart(finalText));
            }
        }
    } while (false);
    Engine::setTurn(0, false, nullptr);

    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(job->user, job->chat);
    if (!c) return;
    Json m = Json::object();
    m["role"] = "assistant"; m["text"] = finalText;
    m["parts"] = job->parts;
    if (who.id != "default") m["character"] = who.name;
    if (who.child) { m["child"] = true; job->thought.clear(); }
    job->guarded = false;
    if (!job->files.a.empty()) m["files"] = job->files;
    if (!job->thought.empty()) m["thought"] = job->thought;
    bool usedTools = false;
    for (auto& t : trace.a) usedTools |= t.str("role") == "tool";
    if (usedTools) m["trace"] = trace;
    if (who.child && (cancelled || job->cancel || !err.empty())) { m["text"] = std::string(); m["parts"] = Json::array(); m.erase("trace"); }
    if (!err.empty() && !cancelled) {
        // engine messages can hold folder names: anonymous visitors and web users get a plain sentence
        sys::log("answer failed: " + err);
        m["error"] = job->trusted ? err : std::string("the answer failed: try again, or ask the owner of this server");
        job->failure = m.str("error");
    }
    if (cancelled || job->cancel) m["note"] = "stopped";
    else if (finish == "length") m["note"] = "cut off: the length limit was reached";
    else if (finish == "steps") m["note"] = "the step limit was reached: say \"continue\" to go on";
    if (totalTokens) { m["tokens"] = totalTokens; m["speed"] = r.tokensPerSecond; m["promptTokens"] = lastPrompt; }
    m["seconds"] = sys::now() - job->started;
    c->doc["messages"].push(m);
    answered_.insert(job->user + "/" + job->chat);
    if (used) c->doc["used"] = used;
    save(job->user, *c);
}

// What the picture tool needs to know about the chat.
void Chats::imageContext(const JobPtr& job, const Json& doc, AgentContext& ctx, std::string& imageTool) {
    const auto& all = doc.get("messages").a;
    for (size_t i = all.size(); i-- > 0;)
        if (all[i].str("role") == "user") { ctx.userText = all[i].str("text"); break; }
    for (size_t i = all.size(); i-- > 0 && ctx.lastPicture.empty();) {
        const auto& files = all[i].get("files").a;
        for (size_t k = files.size(); k-- > 0;)
            if (isImage(files[k].asStr())) { ctx.lastPicture = sys::join(userDir(job->user), files[k].asStr()); break; }
    }
    {
        std::lock_guard<std::mutex> g(m_);
        for (size_t k = job->files.a.size(); k-- > 0;)
            if (isImage(job->files.a[k].asStr())) { ctx.lastPicture = sys::join(userDir(job->user), job->files.a[k].asStr()); break; }
    }
    for (auto& m : all)
        for (auto& f : m.get("files").a)
            if (f.asStr().find("..") == std::string::npos) ctx.files.push_back(sys::join(userDir(job->user), f.asStr()));
    {
        std::lock_guard<std::mutex> g(m_);
        for (auto& f : job->files.a) ctx.files.push_back(sys::join(userDir(job->user), f.asStr()));
    }
    ctx.model = job->model;
    imageTool = doc.str("imageTool");
    ctx.imageTool = &imageTool;
    ctx.imageAllowed = [this, job](std::string& why) {
        if (!anonymous(job->user)) return true;
        const int most = Settings::get().num("anonymous_images");
        std::lock_guard<std::mutex> g(m_);
        Chat* c = find(job->user, job->chat);
        if (c && c->doc.integer("pictures", 0) < most) return true;
        why = most <= 0 ? "visitors cannot make pictures here: log in" : "anonymous visitors can make " + std::to_string(most) + " picture(s) per visit: log in to make more";
        return false;
    };
    ctx.imageCounted = [this, job] {
        std::lock_guard<std::mutex> g(m_);
        if (Chat* c = find(job->user, job->chat)) c->doc["pictures"] = c->doc.integer("pictures", 0) + 1;
    };
}

bool Chats::redo(const std::string& owner, const std::string& id, int message, int part, const std::string& tool, const std::string& model,
                 bool trusted, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) { err = "this chat no longer exists"; return false; }
    const auto& all = c->doc.get("messages").a;
    Json meta;
    if (message >= 0 && message < (int)all.size()) {
        const auto& parts = all[(size_t)message].get("parts").a;
        if (part >= 0 && part < (int)parts.size()) meta = parts[(size_t)part].get("image");
    }
    if (meta.isNull()) { err = "that picture is not there any more"; return false; }
    if (tool != "internal" && tool != "bakery") { err = "unknown generator"; return false; }
    if (!model.empty()) {
        bool known = false;
        for (auto& m : images::models()) known |= m == model;
        if (!known) { err = "unknown image model"; return false; }
    }
    auto job = std::make_shared<Job>();
    job->user = owner; job->chat = id; job->title = c->doc.str("title"); job->trusted = trusted && !anonymous(owner);
    job->again = meta; job->againTool = tool; job->againModel = model;
    return enqueue(job, err);
}

void Chats::redoJob(const JobPtr& job) {
    Json doc;
    { std::lock_guard<std::mutex> g(m_); Chat* c = find(job->user, job->chat); if (!c) return; doc = c->doc; job->phase = "preparing"; }
    std::string imageTool;
    AgentContext ctx;
    ctx.owner = job->user; ctx.trusted = job->trusted; ctx.cancel = &job->cancel;
    ctx.progress = [&](const std::string& p) { std::lock_guard<std::mutex> g(m_); job->phase = p; };
    ctx.artifact = [&](const std::string& rel) { noteArtifact(job, rel); };
    imageContext(job, doc, ctx, imageTool);
    const Json& meta = job->again;
    images::Request rq;
    rq.tool = job->againTool; rq.model = job->againModel; rq.prompt = meta.str("prompt"); rq.shape = meta.str("shape", "square");
    rq.seed = (long long)meta.num("seed", -1); rq.strength = meta.integer("strength", 60);
    rq.avoid = meta.str("avoid"); rq.pre = meta.str("pre"); rq.width = meta.integer("width", 0); rq.height = meta.integer("height", 0);
    const std::string source = meta.str("source");
    if (!source.empty() && source.find("..") == std::string::npos) rq.source = sys::join(userDir(job->user), source);
    ToolResult res;
    std::string why;
    if (!ctx.imageAllowed(why)) { res.ok = false; res.title = "Picture"; res.shown = why; }
    else res = agent::picture(ctx, rq, meta.str("asked"));
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(job->user, job->chat);
    if (!c) return;
    Json p = Json::object();
    p["type"] = "tool"; p["name"] = "generate_image"; p["title"] = sys::toUtf8(res.title); p["shown"] = sys::toUtf8(res.shown); p["ok"] = res.ok;
    if (!res.image.isNull()) p["image"] = res.image;
    if (!res.ok) job->failure = sys::toUtf8(res.shown.empty() ? res.title : res.shown);
    Json m = Json::object(), parts = Json::array();
    parts.push(p);
    m["role"] = "assistant"; m["text"] = res.ok ? std::string("The picture was made again.") : std::string();
    m["parts"] = parts;
    if (!job->files.a.empty()) m["files"] = job->files;
    if (job->cancel) m["note"] = "stopped";
    m["seconds"] = sys::now() - job->started;
    c->doc["messages"].push(m);
    save(job->user, *c);
}

// "/image ...": straight to the picture generator, without loading or asking the chat model.
void Chats::directJob(const JobPtr& job) {
    Json doc;
    { std::lock_guard<std::mutex> g(m_); Chat* c = find(job->user, job->chat); if (!c) return; doc = c->doc; job->phase = "preparing"; }
    std::string imageTool;
    AgentContext ctx;
    ctx.owner = job->user; ctx.trusted = job->trusted; ctx.cancel = &job->cancel;
    ctx.ask = [&](const Ask& a) { return this->ask(job, a); };
    ctx.progress = [&](const std::string& p) { std::lock_guard<std::mutex> g(m_); job->phase = p; };
    ctx.artifact = [&](const std::string& rel) { noteArtifact(job, rel); };
    imageContext(job, doc, ctx, imageTool);
    images::Request rq;
    std::string why;
    ToolResult res;
    res.ok = false; res.title = "Picture";
    if (!parseImageCommand(job->direct, rq, why)) res.shown = why;
    else if (!ctx.imageAllowed(why)) res.shown = why;
    else {
        if (agent::chooseTool(ctx, rq.tool, res)) {
            res = agent::picture(ctx, rq, rq.prompt);
        }
    }
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(job->user, job->chat);
    if (!c) return;
    if (!imageTool.empty()) c->doc["imageTool"] = imageTool;
    Json p = Json::object();
    p["type"] = "tool"; p["name"] = "generate_image"; p["title"] = sys::toUtf8(res.title); p["shown"] = sys::toUtf8(res.shown); p["ok"] = res.ok;
    if (!res.image.isNull()) p["image"] = res.image;
    if (!res.ok) job->failure = sys::toUtf8(res.shown.empty() ? res.title : res.shown);
    Json m = Json::object(), parts = Json::array();
    parts.push(p);
    m["role"] = "assistant"; m["text"] = std::string(); m["direct"] = true;
    m["parts"] = parts;
    if (!job->files.a.empty()) m["files"] = job->files;
    if (job->cancel) m["note"] = "stopped";
    m["seconds"] = sys::now() - job->started;
    c->doc["messages"].push(m);
    save(job->user, *c);
}
