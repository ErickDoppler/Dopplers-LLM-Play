// Runs llama.cpp's llama-server as a private child process: picks the backend and context size,
// starts and stops it, and streams chat completions from it.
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
    static Engine& get();
    ~Engine();
    std::vector<std::string> models();                 // .gguf files in MODEL (without vision files)
    std::string chosenModel();                         // "" when there is none
    // the model that answers the owner and users, or the one chosen for anonymous visitors ("" when it is missing)
    std::string modelFor(bool anonymous);
    std::string visionFor(const std::string& model);   // matching mmproj file or ""
    std::vector<Device> devices(bool refresh = false);
    bool installed();                                  // llama-server.exe is there
    static bool isStrata(const std::string& model);    // a .strata pack: run by STRATA's engine, not llama.cpp
    static std::string strataExe();                    // "" when it is not installed
    static std::string strataVision(const std::string& model);
    void start();                                      // returns at once; loading goes on in the background
    void stop();                                       // also ends a model test
    static std::string modelPath(const std::string& model);   // names are relative to MODEL, full paths are kept
    // loads a model, asks it one short question and reports; the chosen model stays chosen
    bool startTest(const std::string& model, const std::string& vision, std::string& err);
    TestState testState();
    // loads this model when another one (or none) is loaded and tells how it runs. One model is loaded at a time:
    // answers that need another one wait. priority (the owner and users) goes before visitors.
    bool prepare(const std::string& model, bool priority, const std::atomic<bool>& cancel, EngineInfo& loaded, std::string& err);
    EngineInfo info();
    // maxTokens: limit of the answer, 0 = none
    // gives the memory of the language model to someone else for a while: unloads it, answers wait
    struct Loan { Engine* engine = nullptr; ~Loan(); };
    bool lend(Loan& loan, const std::atomic<bool>& cancel);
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
    struct Plan { std::string backend, device, placement; int context = 0; };
    std::string expertPlacement(const std::string& model, const Device& d, int context);
    void loader(std::string model);
    void startModel(const std::string& model);
    Reply chatNow(const Json& messages, const Json& tools, const std::string& reasoning, int maxTokens, const std::atomic<bool>& cancel,
                  const std::function<void(const Delta&)>& onDelta);
    std::mutex lendMutex_;
    std::atomic<bool> lent_{false};
    std::atomic<int> answering_{0};
    void halt();
    void runTest(const std::string& model, const std::string& vision);
    std::thread testThread_;
    std::mutex testStart_;
    std::atomic<bool> testing_{false}, testCancel_{false};
    std::string testModel_, testVision_;
    TestState test_;
    bool launch(const std::string& model, const Plan& p, std::string& err);
    int pickContext(const std::string& model, const std::string& vision, const std::string& backend, const Device* d);
    void killProcess();
    bool launchStrata(const std::string& model, std::string& err);
    Reply chatStrata(const Json& messages, const Json& tools, const std::string& reasoning, int maxTokens, const std::atomic<bool>& cancel,
                     const std::function<void(const Delta&)>& onDelta);
    strata::Process strata_;
    std::atomic<bool> strataOn_{false};
    std::mutex strataTurn_;
    qwen4::Tokenizer tok_;
    std::string tokFor_;
    std::mutex m_, startStop_;
    EngineInfo info_;
    std::thread th_;
    std::atomic<bool> abort_{false};
    HANDLE process_ = nullptr, job_ = nullptr;
    int port_ = 0;
    std::string key_;
    std::mutex devM_;
    std::vector<Device> devices_;
    bool devicesKnown_ = false;
    std::string devicesStamp_;
};
