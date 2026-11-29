// Watches how much one program really uses the graphics adapters (Windows performance counters, any vendor).
// Used to find out whether Vulkan silently stops using an integrated graphics processor.
#pragma once
#include <atomic>
#include <map>
#include <string>
#include <thread>

namespace gpumon {
// every adapter of this PC: name, vendor, memory, driver version, LUID - one per line
std::string adapters();
// name of the adapter with the most own video memory, "" when none
std::string mainAdapter();
unsigned long long mainAdapterMemory();            // its own video memory, bytes (small for integrated graphics)
}

class GpuWatch {
public:
    // starts sampling the process once a second; samples (a function of one line) may be empty
    void start(unsigned long pid);
    void stop();
    ~GpuWatch() { stop(); }
    std::string timeline() const { return timeline_; }   // one line per sample, valid after stop()
    std::string summary() const;                         // per adapter: average and peak use, peak memory
    double peakUse() const;                              // highest use seen on any adapter, percent; -1 when unknown
private:
    struct Adapter { double sum = 0, peak = 0, dedicated = 0, shared = 0; };
    void run(unsigned long pid);
    std::thread th_;
    std::atomic<bool> quit_{false};
    std::map<std::string, Adapter> seen_;
    std::string timeline_, error_;
    int samples_ = 0;
};
