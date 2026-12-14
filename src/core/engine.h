// Runs STRATA's engines (github.com/Niko1221/Strata) as a private child process: one for Inkling-2-Mini (.gguf files
// and .strata packs) and one for Qwen4 (.strata packs). The model file decides which. They take token numbers and give
// token numbers back, so the prompt and the reading of the answer happen here (qwen4.h, inkling.h).
#pragma once
#include <winsock2.h>
#include <windows.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "core/qwen4.h"
#include "core/strata.h"
#include "core/turns.h"
#include "util/json.h"

struct Device { std::string id, name; unsigned long long totalMiB = 0, freeMiB = 0; };

struct TestState { bool running = false, ok = false; std::string stage, result, path; };

struct EngineInfo {
    std::string phase = "stopped";     // stopped, starting, ready, failed
    std::string error, model, backend, device;
    int context = 0, parallel = 0;
    bool vision = false;
    double loadSeconds = 0;
};

struct Delta { std::string text, reasoning; bool tool = false; int promptDone = -1, promptTotal = 0; };
struct ToolCall { std::string id, name, args; };
struct Reply {
    bool ok = false, cancelled = false;
    std::string error, finish;
    int promptTokens = 0, tokens = 0;
    double tokensPerSecond = 0;
    std::vector<ToolCall> calls;
};

class Engine {
public:
    enum class Family { Inkling, Qwen4 };
    static Engine& get();
    ~Engine();
    std::vector<std::string> models();                 // model files in MODEL (without vision and helper files)
    std::string chosenModel();                         // "" when there is none
    // the model that answers the owner and users, or the one chosen for anonymous visitors ("" when it is missing)
    std::string modelFor(bool anonymous);
    std::string visionFor(const std::string& model);   // the picture file that goes with it, or ""
    std::vector<Device> devices();                     // NVIDIA cards
    static Family family(const std::string& model);
    static std::string engineExe(Family f);            // "" when it is not installed
    void start();                                      // returns at once; loading goes on in the background
    void stop();                                       // also ends a model test
    void closing() { closing_ = true; warmStop_ = true; }   // the app is exiting: nothing gets loaded or read again
    void warmCache(const std::string& model);         // with plentyOfRam(): reads the files that stay cached into memory
    static bool plentyOfRam();                         // 64 GB or more: the model's files stay cached in memory
    static std::string modelPath(const std::string& model);   // names are relative to MODEL, full paths are kept
    // loads a model, asks it one short question and reports; the chosen model stays chosen
    bool startTest(const std::string& model, const std::string& vision, std::string& err);
    TestState testState();
    // loads this model when another one (or none) is loaded and tells how it runs. One model is loaded at a time:
    // answers that need another one wait. priority (the owner and users) goes before visitors.
    bool prepare(const std::string& model, bool priority, const std::atomic<bool>& cancel, EngineInfo& loaded, std::string& err);
    EngineInfo info();
    // gives the graphics memory of the language model to someone else for a while: unloads it, answers wait. With
    // plentyOfRam() a model that was loaded is loaded again as soon as the loan ends
    struct Loan { Engine* engine = nullptr; ~Loan(); };
    bool lend(Loan& loan, const std::atomic<bool>& cancel);
    // for the requests this thread makes next: how many the task has had, whether another answer is under way, and
    // where to say that it waits its turn
    static void setTurn(int had, bool beside, std::function<void(bool)> waiting);
    // maxTokens: limit of the answer, 0 = none
    Reply chat(const std::string& model, bool priority, const Json& messages, const Json& tools, const std::string& reasoning,
               int maxTokens, const std::atomic<bool>& cancel, const std::function<void(const Delta&)>& onDelta);
private:
    // a place at the loaded model: while one is held, no other model can be loaded
    bool acquire(const std::string& model, bool priority, const std::atomic<bool>& cancel);
    void release() { answering_--; }
    bool ensure(const std::string& model, const std::atomic<bool>& cancel, std::string& err);   // while holding a place
    std::string heldModel_;                            // what the places are for (lendMutex_)
    int priorityWaiting_ = 0;                          // (lendMutex_)
    std::mutex switch_;
    void loader(std::string model);
    void startModel(const std::string& model);
    bool launch(const std::string& model, std::string& err);
    bool loadTokenizer(const std::string& model, std::string& err);
    Reply chatNow(const Json& messages, const Json& tools, const std::string& reasoning, int maxTokens, const std::atomic<bool>& cancel,
                  const std::function<void(const Delta&)>& onDelta);
    std::mutex lendMutex_;
    std::atomic<bool> lent_{false};
    std::atomic<int> answering_{0};
    void halt();
    void giveBack();                                   // a loan ends
    std::string reload_;                               // what to load again then (lendMutex_)
    std::atomic<bool> closing_{false};
    void warm(const std::string& file);                // reads a file in the background, into the file cache
    std::atomic<bool> warming_{false};
    std::thread warm_;
    std::atomic<bool> warmStop_{false};
    void runTest(const std::string& model, const std::string& vision);
    std::thread testThread_;
    std::mutex testStart_;
    std::atomic<bool> testing_{false}, testCancel_{false};
    std::string testModel_, testVision_;
    TestState test_;
    strata::Process strata_;
    std::atomic<bool> running_{false};
    // what each of the engine's slots has read, to send a conversation where it was before (turn_ taken)
    struct Slot { std::vector<int> held; unsigned long long used = 0; };
    std::vector<Slot> slots_;
    unsigned long long uses_ = 0;
    int slotFor(const std::vector<int>& ids);
    Turns turn_;                                       // the engine answers one request at a time
    qwen4::Tokenizer tok_;
    std::string tokFor_;
    Family family_ = Family::Inkling;                  // of the loaded model
    std::mutex m_, startStop_;
    EngineInfo info_;
    std::thread th_;
    std::atomic<bool> abort_{false};
    HANDLE job_ = nullptr;
    std::mutex devM_;
    std::vector<Device> devices_;
    double devicesAt_ = 0;
};
