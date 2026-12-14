// Drives one of STRATA's engines (github.com/Niko1221/Strata, MIT) as a child process over its line
// protocol: token numbers in, token numbers out. One request at a time; the engine keeps what it has read and only
// reads what is new when the next prompt continues the last one. With --parallel N it has N slots, each keeping its
// own conversation (only the first one drafts tokens ahead, so the others write more slowly).
#pragma once
#include <winsock2.h>
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace strata {

struct Sampling { double temperature = 1.0, topP = 0.95, minP = 0.0, presence = 0.0; int topK = 20; };
struct Stats {
    bool ok = false;
    std::string error, finish;          // finish: stop, length, cancel
    int generated = 0, prompt = 0, reused = 0, draftsTaken = 0, draftsOffered = 0;
    double promptMs = 0, decodeMs = 0;
};

class Process {
public:
    ~Process() { stop(); }
    // runs the engine and waits until it is READY; log gets its own messages
    bool start(const std::string& exe, const std::vector<std::string>& args, const std::string& log, HANDLE job,
               const std::atomic<bool>& abort, std::string& err);
    void stop();
    bool alive() const;
    DWORD pid() const;
    int context() const { return context_; }
    const std::string& info() const { return info_; }       // the engine's INFO line
    // images: files, one for each picture place in the prompt. slot: 0, or one of the engine's further slots
    Stats generate(const std::vector<int>& ids, const std::vector<std::string>& images, int maxNew, const Sampling& s,
                   const std::atomic<bool>& cancel, const std::function<void(int)>& token,
                   const std::function<void(int done, int total)>& progress, int slot = 0);
private:
    bool send(const std::string& line);
    bool line(std::string& out, int waitMs);
    void read();
    HANDLE process_ = nullptr, in_ = nullptr, out_ = nullptr;
    std::thread reader_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::string> lines_;
    bool eof_ = false;
    int context_ = 0;
    std::string info_;
};

}
