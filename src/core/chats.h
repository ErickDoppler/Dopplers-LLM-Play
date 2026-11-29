// Chat sessions, stored as OUTPUT\<user>\chats\<id>.json, and the answer queue (N at a time, others wait).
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
    void start();                                   // loads the chats and starts the workers
    void shutdown();
    std::string create(const std::string& user);
    Json list(const std::string& user);             // [{id,title,updated,busy}] newest first
    Json view(const std::string& user, const std::string& id);    // {id,title,rev,messages:[...]} or null
    long long rev(const std::string& user, const std::string& id);
    // files: paths relative to OUTPUT\<user>
    bool send(const std::string& user, const std::string& id, const std::string& text,
              const std::vector<std::string>& files, const std::string& reasoning, std::string& err);
    void stop(const std::string& user, const std::string& id);
    Json tasks(const std::string& user);            // running and waiting answers
    static std::string userDir(const std::string& user);
private:
    struct Chat { Json doc; long long rev = 1; };
    struct Job {
        std::string user, chat, title, phase = "waiting", reasoning;
        std::atomic<bool> cancel{false};
        std::string text, thought;
        double started = 0, speed = 0;
        int tokens = 0, promptDone = 0, promptTotal = 0;
    };
    void load(const std::string& user);
    void save(const std::string& user, Chat& c);
    Chat* find(const std::string& user, const std::string& id);
    void worker();
    void run(const std::shared_ptr<Job>& job);
    Json engineMessages(const std::string& user, const Json& doc);
    std::mutex m_;
    std::condition_variable cv_;
    std::map<std::string, std::map<std::string, Chat>> users_;
    std::set<std::string> loaded_;
    std::deque<std::shared_ptr<Job>> queue_;
    std::vector<std::shared_ptr<Job>> active_;
    std::vector<std::thread> workers_;
    bool quit_ = false;
};
