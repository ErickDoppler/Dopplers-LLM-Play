// The model answers one request at a time. When several answers are being made at once they take turns, one request
// each: the one that has had the fewest turns goes first, so a new message is answered before a long task goes on.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <set>
#include <utility>

class Turns {
public:
    // false: cancelled while waiting. waiting(true) is told when it has to wait, waiting(false) when its turn comes.
    bool take(int had, const std::atomic<bool>& cancel, const std::function<void(bool)>& waiting) {
        std::unique_lock<std::mutex> g(m_);
        const std::pair<int, unsigned long long> mine{had, ++arrived_};
        waiting_.insert(mine);
        bool told = false;
        while (taken_ || *waiting_.begin() != mine) {
            if (cancel) { waiting_.erase(mine); cv_.notify_all(); return false; }
            if (!told && waiting) { told = true; g.unlock(); waiting(true); g.lock(); continue; }
            cv_.wait_for(g, std::chrono::milliseconds(100));
        }
        waiting_.erase(mine);
        taken_ = true;
        g.unlock();
        if (told) waiting(false);
        return true;
    }
    void give() {
        { std::lock_guard<std::mutex> g(m_); taken_ = false; }
        cv_.notify_all();
    }
private:
    std::mutex m_;
    std::condition_variable cv_;
    std::set<std::pair<int, unsigned long long>> waiting_;
    unsigned long long arrived_ = 0;
    bool taken_ = false;
};
