// Chat sessions, the answer queue (N at a time, others wait), the agent loop and context compression.
// An "owner" is "default", a web user name, or "~token" for an anonymous visitor.
// Chats are stored as OUTPUT\<owner>\chats\<id>.json; anonymous chats live in memory only.
// A stored answer holds "parts" (what the user sees: text and tool steps) and "trace" (what the model saw).
// A compressed chat holds "summary" and "summaryUpto": messages before that index are replaced by the summary
// when talking to the model; they stay in the file and on screen.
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
#include "core/agent.h"
#include "core/engine.h"
#include "util/json.h"

class Chats {
public:
    static Chats& get();
    void start();                                   // clears old anonymous files and starts the queue
    void shutdown();
    // fresh: a new one even when an empty chat is there to be used again
    std::string create(const std::string& owner, const std::string& group = "", bool fresh = false);
    Json list(const std::string& owner);            // [{id,title,group,updated,busy,asking}] newest first
    Json search(const std::string& owner, const std::string& text);   // [{id,title,updated,hits,message,snippet}] newest first
    Json groups(const std::string& owner);          // ["name", ...]
    // full = for the app's own window: includes the project folder
    Json view(const std::string& owner, const std::string& id, bool full);
    long long rev(const std::string& owner, const std::string& id);
    // files: paths relative to the owner's folder. trusted: sent from the app's own window (agent tools).
    bool send(const std::string& owner, const std::string& id, const std::string& text,
              const std::vector<std::string>& files, const std::string& reasoning, bool trusted, std::string& err,
              bool spoken = false);       // said aloud in hands-free talk and written down by the computer
    bool compress(const std::string& owner, const std::string& id, std::string& err);
    // makes the picture of one step again with another generator or model
    bool redo(const std::string& owner, const std::string& id, int message, int part, const std::string& tool, const std::string& model,
              bool trusted, std::string& err);
    // the user's reply to a permission question
    bool answer(const std::string& owner, const std::string& id, int askId, const std::string& choice, const std::string& value, bool desktop);
    bool setProject(const std::string& owner, const std::string& id, const std::string& folder, std::string& err);
    void stop(const std::string& owner, const std::string& id);
    bool anyBusy();
    bool busy(const std::string& chat);             // an answer of this chat is being made
    // for the tray: how much is going on, whether something waits for an answer, and the owner's finished answers
    void activity(int& running, bool& asking, unsigned long& finished);
    bool rename(const std::string& owner, const std::string& id, const std::string& title, std::string& err);
    bool move(const std::string& owner, const std::string& id, const std::string& group, std::string& err);
    // copy of a chat, up to and including message `upto` (-1: all of it)
    // picks: only these messages (by number) go into the new chat; empty = everything up to "upto"
    std::string fork(const std::string& owner, const std::string& id, int upto, std::string& err, const std::vector<int>& picks = {});
    bool erase(const std::string& owner, const std::string& id, std::string& err);
    // action: create, rename (to), delete (its chats stay, without a group)
    bool group(const std::string& owner, const std::string& action, const std::string& name, const std::string& to, std::string& err);
    void drop(const std::string& owner);            // forgets an anonymous visitor and removes its files
    Json tasks(const std::string& owner, bool full);   // running and waiting answers
    // the artifacts this chat made, as "artifacts/name"
    std::set<std::string> artifactsOf(const std::string& owner, const std::string& chat);
    // finished tasks, newest first: [{id,chat,title,kind,status,why,seconds,tokens,when}]
    Json history(const std::string& owner);
    void forget(const std::string& owner, const std::vector<std::string>& ids, bool all);
    // the files the assistant made, as "artifacts/name"; deleting moves them to the Recycle Bin
    bool removeArtifacts(const std::string& owner, const std::vector<std::string>& paths, std::string& err);
    bool renameArtifact(const std::string& owner, const std::string& path, const std::string& name, std::string& err);
    // copies without overwriting anything; returns how many, -1 on failure
    int copyArtifacts(const std::string& owner, const std::vector<std::string>& paths, const std::string& folder, std::string& err);
    static std::string userDir(const std::string& owner);
    void addMade(const std::string& owner, const std::string& chat, const std::string& rel);   // a file made for a chat outside an answer
    // adds a finished exchange (a scheduled run) to the chat, making it first when "id" is empty or gone
    void report(const std::string& owner, std::string& id, const std::string& title, const std::string& asked, const std::string& answer,
                const std::string& file);
private:
    struct Chat { Json doc; long long rev = 1; bool allowEdits = false; std::set<std::string> browserAllowed; };
    std::set<std::string> answered_;              // chats that got an answer since the program started (under m_)
    struct Job {
        std::string user, chat, title, phase = "waiting", reasoning;
        bool trusted = false, compressOnly = false;
        bool guarded = false;                        // for a child: nothing is shown before it was checked
        std::string who;                             // the character answering, shown from the start ("" for Default)
        std::string model;                           // the language model that answers this task
        Json again;                                  // "make it again": the stored picture settings
        std::string againTool, againModel;
        std::string direct;                          // a "/image" command: no chat model involved
        std::string failure;                         // why the task failed, for the task list
        std::atomic<bool> cancel{false};
        Json parts = Json::array(), files = Json::array();
        std::string thought;
        double started = 0, speed = 0, generating = 0;
        int tokens = 0, promptDone = 0, promptTotal = 0;
        // permission question
        Json question;                               // null when nothing is asked
        int askId = 0;
        bool asking = false, answered = false;
        Answer reply;
    };
    using JobPtr = std::shared_ptr<Job>;
    static bool anonymous(const std::string& owner) { return !owner.empty() && owner[0] == '~'; }
    void load(const std::string& owner);
    void save(const std::string& owner, Chat& c, bool touch = true);
    void saveGroups(const std::string& owner);
    Chat* find(const std::string& owner, const std::string& id);
    JobPtr jobOf(const std::string& owner, const std::string& id);
    bool enqueue(const JobPtr& job, std::string& err);
    JobPtr nextJob();
    void dispatch();
    void run(const JobPtr& job);
    void answerJob(const JobPtr& job);
    void redoJob(const JobPtr& job);
    void directJob(const JobPtr& job);
    void noteArtifact(const JobPtr& job, const std::string& rel);
    void loadHistory(const std::string& owner);
    void saveHistory(const std::string& owner);
    void record(const JobPtr& job);                 // adds a task to the finished ones
    void imageContext(const JobPtr& job, const Json& doc, AgentContext& ctx, std::string& imageTool);
    bool summarise(const JobPtr& job, bool keepLast, std::string& err);
    Answer ask(const JobPtr& job, const Ask& a);
    Json engineMessages(const std::string& owner, const Json& doc, const EngineInfo& loaded);
    std::mutex m_;
    std::condition_variable cv_;
    std::map<std::string, std::map<std::string, Chat>> users_;
    std::map<std::string, std::vector<std::string>> groups_;
    std::set<std::string> loaded_;
    std::map<std::string, std::vector<Json>> history_;
    std::deque<JobPtr> queue_;
    std::vector<JobPtr> active_;
    std::thread dispatcher_;
    int parallel_ = 2, asks_ = 0;
    unsigned long finished_ = 0;
    bool quit_ = false;
};
