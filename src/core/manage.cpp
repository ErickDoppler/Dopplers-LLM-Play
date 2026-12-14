// The parts of Chats that manage what answers leave behind: the list of finished tasks and the artifacts.
#include "core/chats.h"
#include "util/sys.h"
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cstring>

namespace {
constexpr size_t mostFinished = 200;                      // per user; older entries drop off

// "artifacts/name": one file directly inside the owner's artifacts folder
bool artifactPath(const std::string& rel) {
    if (rel.rfind("artifacts/", 0) != 0) return false;
    const std::string n = rel.substr(10);
    return !n.empty() && n.find_first_of("/\\:*?\"<>|") == std::string::npos && n.find("..") == std::string::npos &&
           n.back() != '.' && n.back() != ' ';
}
std::string fullPath(const std::string& owner, std::string rel) {
    std::replace(rel.begin(), rel.end(), '/', '\\');
    return sys::join(Chats::userDir(owner), rel);
}
bool isFile(const std::string& path) {
    const DWORD a = GetFileAttributesW(sys::widen(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
// to the Recycle Bin; drives without one delete for good
bool recycle(const std::string& path) {
    std::wstring from = sys::widen(path);
    from.push_back(0);                                    // the list of files ends with two zeros
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}
}

// ---------------- finished tasks

void Chats::loadHistory(const std::string& owner) {       // m_ is held
    if (history_.count(owner)) return;
    auto& list = history_[owner];
    std::string text; bool ok = false;
    if (anonymous(owner) || !sys::readFile(sys::join(userDir(owner), "tasks.json"), text)) return;
    const Json j = Json::parse(text, &ok);
    if (ok) for (auto& t : j.get("tasks").a) list.push_back(t);
}

void Chats::saveHistory(const std::string& owner) {       // m_ is held
    if (anonymous(owner)) return;                         // visitors' tasks live in memory only
    Json a = Json::array();
    for (auto& t : history_[owner]) a.push(t);
    Json j = Json::object(); j["tasks"] = a;
    if (!sys::writeFile(sys::join(userDir(owner), "tasks.json"), j.dump(1))) sys::log("cannot save the task list");
}

void Chats::record(const JobPtr& job) {                   // m_ is held
    if (anonymous(job->user) && !users_.count(job->user)) return;      // the visitor has left
    loadHistory(job->user);
    Json t = Json::object();
    t["id"] = sys::timestamp() + "-" + sys::randomHex(4);
    t["chat"] = job->chat; t["title"] = job->title;
    t["kind"] = std::string(job->compressOnly ? "compression" : !job->again.isNull() || !job->direct.empty() ? "picture" : "answer");
    t["status"] = std::string(job->cancel ? "stopped" : !job->failure.empty() ? "failed" : "done");
    if (!job->cancel && !job->failure.empty()) t["why"] = job->failure.substr(0, job->failure.find('\n'));
    t["seconds"] = job->started ? sys::now() - job->started : 0.0;
    t["tokens"] = job->tokens;
    t["when"] = (long long)sys::epoch();
    auto& list = history_[job->user];
    list.insert(list.begin(), t);                         // newest first
    if (list.size() > mostFinished) list.resize(mostFinished);
    saveHistory(job->user);
}

Json Chats::history(const std::string& owner) {
    std::lock_guard<std::mutex> g(m_);
    loadHistory(owner);
    Json out = Json::array();
    for (auto& t : history_[owner]) out.push(t);
    return out;
}

void Chats::forget(const std::string& owner, const std::vector<std::string>& ids, bool all) {
    std::lock_guard<std::mutex> g(m_);
    loadHistory(owner);
    auto& list = history_[owner];
    if (all) list.clear();
    else list.erase(std::remove_if(list.begin(), list.end(), [&](const Json& t) {
        return std::find(ids.begin(), ids.end(), t.str("id")) != ids.end();
    }), list.end());
    saveHistory(owner);
}

// ---------------- artifacts

bool Chats::removeArtifacts(const std::string& owner, const std::vector<std::string>& paths, std::string& err) {
    int failed = 0;
    std::string first;
    for (auto& rel : paths) {
        if (!artifactPath(rel)) continue;
        const std::string full = fullPath(owner, rel);
        if (!isFile(full)) continue;                      // gone already
        // a visitor's files must not stay behind anywhere
        const bool ok = anonymous(owner) ? sys::removeFile(full) : recycle(full);
        if (!ok) { failed++; if (first.empty()) first = rel.substr(10); }
    }
    if (!failed) return true;
    err = "cannot delete " + first + (failed > 1 ? " and " + std::to_string(failed - 1) + " more" : "") + ": it may be open in another program";
    return false;
}

bool Chats::renameArtifact(const std::string& owner, const std::string& path, const std::string& name, std::string& err) {
    std::string n = sys::trim(name);
    if (!artifactPath(path)) { err = "that file cannot be renamed"; return false; }
    const std::string old = path.substr(10);
    const size_t dot = old.rfind('.');
    // the file keeps its type: a missing or different ending is added
    if (dot != std::string::npos && dot > 0) {
        const std::string ext = sys::lower(old.substr(dot));
        if (n.size() <= ext.size() || sys::lower(n.substr(n.size() - ext.size())) != ext) n += old.substr(dot);
    }
    const std::string to = "artifacts/" + n;
    if (n.size() > 150 || !artifactPath(to) || std::any_of(n.begin(), n.end(), [](unsigned char c) { return c < 32; }) || n[0] == '.') {
        err = "a file cannot have that name"; return false;
    }
    if (to == path) return true;
    std::lock_guard<std::mutex> g(m_);
    for (auto& j : active_) if (j->user == owner) { err = "wait until your running tasks are finished"; return false; }
    if (!isFile(fullPath(owner, path))) { err = "the file is gone"; return false; }
    // MoveFileW never replaces another file (a change of capitals only is allowed)
    if (!MoveFileW(sys::widen(fullPath(owner, path)).c_str(), sys::widen(fullPath(owner, to)).c_str())) {
        err = GetLastError() == ERROR_ALREADY_EXISTS ? "a file with that name exists already" : "the file cannot be renamed: it may be open in another program";
        return false;
    }
    // the chats that show the file follow it
    load(owner);
    for (auto& kv : users_[owner]) {
        bool changed = false;
        for (auto& m : kv.second.doc["messages"].a) {
            if (!m.get("files").a.empty())
                for (auto& f : m["files"].a) if (f.asStr() == path) { f = to; changed = true; }
            if (!m.get("parts").a.empty())
                for (auto& p : m["parts"].a) {
                    if (p.get("image").isNull()) continue;
                    for (const char* k : {"file", "source"})
                        if (p.get("image").str(k) == path) { p["image"][k] = to; changed = true; }
                }
        }
        if (!kv.second.doc.get("made").a.empty())
            for (auto& f : kv.second.doc["made"].a) if (f.asStr() == path) { f = to; changed = true; }
        if (changed) save(owner, kv.second, false);
    }
    return true;
}

int Chats::copyArtifacts(const std::string& owner, const std::vector<std::string>& paths, const std::string& folder, std::string& err) {
    const DWORD a = GetFileAttributesW(sys::widen(folder).c_str());
    if (folder.empty() || a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) { err = "that folder does not exist"; return -1; }
    int copied = 0;
    for (auto& rel : paths) {
        if (!artifactPath(rel) || !isFile(fullPath(owner, rel))) continue;
        const std::string name = rel.substr(10);
        const size_t dot = name.rfind('.');
        const std::string stem = dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
        const std::string ext = name.substr(stem.size());
        bool ok = false;
        for (int i = 1; i < 1000 && !ok; i++) {           // nothing is overwritten: "name (2).ext"
            const std::string to = sys::join(folder, i == 1 ? name : stem + " (" + std::to_string(i) + ")" + ext);
            ok = CopyFileW(sys::widen(fullPath(owner, rel)).c_str(), sys::widen(to).c_str(), TRUE) != 0;
            if (!ok && GetLastError() != ERROR_FILE_EXISTS) break;
        }
        if (!ok) { err = "cannot copy " + name + " to that folder"; return -1; }
        copied++;
    }
    return copied;
}

// ---------------- which chat made which artifact
// "made" in the chat file records a file as soon as it exists (also when the app ends during the answer). Chats from
// before it was kept, and forks, are covered by the files their answers carry.

void Chats::noteArtifact(const JobPtr& job, const std::string& rel) {
    std::lock_guard<std::mutex> g(m_);
    job->files.push(rel);
    if (Chat* c = find(job->user, job->chat)) {
        Json made = c->doc.get("made").isNull() ? Json::array() : c->doc.get("made");
        made.push(rel);
        c->doc["made"] = made;
        save(job->user, *c, false);
    }
}

void Chats::addMade(const std::string& owner, const std::string& chat, const std::string& rel) {
    std::lock_guard<std::mutex> g(m_);
    if (Chat* c = find(owner, chat)) {
        Json made = c->doc.get("made").isNull() ? Json::array() : c->doc.get("made");
        for (auto& f : made.a) if (f.asStr() == rel) return;
        made.push(rel);
        c->doc["made"] = made;
        save(owner, *c, false);
    }
}

void Chats::report(const std::string& owner, std::string& id, const std::string& title, const std::string& asked, const std::string& answer,
                   const std::string& file) {
    bool there = false;
    { std::lock_guard<std::mutex> g(m_); there = !id.empty() && find(owner, id); }
    if (!there) id = create(owner, "", true);
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, id);
    if (!c) return;
    if (c->doc.str("title") == "New chat") c->doc["title"] = title;
    Json u = Json::object(); u["role"] = "user"; u["text"] = asked; u["time"] = (long long)sys::epoch();
    Json a = Json::object(); a["role"] = "assistant"; a["text"] = answer;
    if (!file.empty()) { Json f = Json::array(); f.push(file); a["files"] = f; }
    if (c->doc.get("messages").a.size() > 400) c->doc["messages"].a.erase(c->doc["messages"].a.begin(), c->doc["messages"].a.begin() + 2);
    c->doc["messages"].push(u);
    c->doc["messages"].push(a);
    save(owner, *c);
}

std::set<std::string> Chats::artifactsOf(const std::string& owner, const std::string& chat) {
    std::set<std::string> out;
    std::lock_guard<std::mutex> g(m_);
    Chat* c = find(owner, chat);
    if (!c) return out;
    for (auto& f : c->doc.get("made").a) out.insert(f.asStr());
    for (auto& m : c->doc.get("messages").a)
        if (m.str("role") == "assistant")                 // what the user attached was not made here
            for (auto& f : m.get("files").a) out.insert(f.asStr());
    return out;
}
