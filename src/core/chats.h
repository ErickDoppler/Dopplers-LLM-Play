// Chat sessions and the answer queue (N at a time, others wait).
// An "owner" is "default", a web user name, or "~token" for an anonymous visitor.
// Chats are stored as OUTPUT\<owner>\chats\<id>.json; anonymous chats live in memory only.
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "util/json.h"

class Chats {
public:
    static Chats& get();
    void start();                                   // clears old anonymous files and starts the workers
    void shutdown();
    std::string create(const std::string& owner, const std::string& group = "");
    Json list(const std::string& owner);            // [{id,title,group,updated,busy}] newest first
    Json groups(const std::string& owner);          // ["name", ...]
    Json view(const std::string& owner, const std::string& id);   // {id,title,rev,messages:[...]} or null
    long long rev(const std::string& owner, const std::string& id);
    // files: paths relative to the owner's folder
    bool send(const std::string& owner, const std::string& id, const std::string& text,
              const std::vector<std::string>& files, const std::string& reasoning, std::string& err);
    void stop(const std::string& owner, const std::string& id);
    bool rename(const std::string& owner, const std::string& id, const std::string& title, std::string& err);
    bool move(const std::string& owner, const std::string& id, const std::string& group, std::string& err);
    // copy of a chat, up to and including message `upto` (-1: all of it)
    std::string fork(const std::string& owner, const std::string& id, int upto, std::string& err);
    bool erase(const std::string& owner, const std::string& id, std::string& err);
    // action: create, rename (to), delete (its chats stay, without a group)
    bool group(const std::string& owner, const std::string& action, const std::string& name, const std::string& to, std::string& err);
    void drop(const std::string& owner);            // forgets an anonymous visitor and removes its files
    Json tasks(const std::string& owner);           // running and waiting answers
    static std::string userDir(const std::string& owner);
private:
    struct Chat { Json doc; long long rev = 1; };
    struct Job {
        std::string user, chat, title, phase = "waiting", reasoning;
        std::atomic<bool> cancel{false};
        std::string text, thought;
        double started = 0, speed = 0;
        int tokens = 0, promptDone = 0, promptTotal = 0;
    };
    static bool anonymous(const std::string& owner) { return !owner.empty() && owner[0] == '~'; }
    void load(const std::string& owner);
    void save(const std::string& owner, Chat& c, bool touch = true);
    void saveGroups(const std::string& owner);
    Chat* find(const std::string& owner, const std::string& id);
    bool busy(const std::string& owner, const std::string& id);
    std::shared_ptr<Job> nextJob();
    void worker();
    void run(const std::shared_ptr<Job>& job);
    Json engineMessages(const std::string& owner, const Json& doc);
    std::mutex m_;
    std::condition_variable cv_;
    std::map<std::string, std::map<std::string, Chat>> users_;
    std::map<std::string, std::vector<std::string>> groups_;
    std::set<std::string> loaded_;
    std::deque<std::shared_ptr<Job>> queue_;
    std::vector<std::shared_ptr<Job>> active_;
    std::vector<std::thread> workers_;
    int parallel_ = 2;
    bool quit_ = false;
};
