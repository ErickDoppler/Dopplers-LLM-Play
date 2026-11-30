// Making pictures: built in with stable-diffusion.cpp (SDXL on CUDA, Vulkan - NVIDIA, AMD, Intel - or the
// processor), or with Dopplers Bakery when its program is set in the settings.
// Every run writes a log to DATA\logs\images with the devices, the engine's output and the graphics use.
#pragma once
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace images {

struct Request {
    std::string tool;                    // "internal" or "bakery"
    std::string prompt;
    std::string avoid;                   // what the user wants left out, as a comma list
    std::string pre;                     // the user's words put in front of the prompt, unchanged
    int width = 0, height = 0;           // the exact size asked for; 0: by the shape
    int genWidth = 0, genHeight = 0;     // set by generate(): the size the generator works at
    std::string shape = "square";        // square, portrait, landscape, wide, tall
    std::string source;                  // full path of a picture to change, "" to make a new one
    int strength = 60;                   // how much of the source may change, percent
    long long seed = -1;                 // -1: a new random one
    std::string output;                  // full path of the .png to write
    std::string model;                   // built-in generator: another model file, "" = the one of the settings
};
struct Result {
    bool ok = false;
    std::string error, backend, model, logFile, gpuNote;
    long long seed = 0;
    int width = 0, height = 0;
    std::string negative;                // the negative prompt that was used
    double seconds = 0;
};

// what a text asks for in so many words
struct Wishes { int sizes = 0, width = 0, height = 0; std::string avoid, pre, rest; };
Wishes wishes(const std::string& text);
std::string avoidList(const std::string& asked);     // "no hats, no cats." -> "hats, cats"
void generationSize(int width, int height, int& gw, int& gh);

bool internalReady(std::string* why = nullptr);
// removes the crash mark of a Bakery job that was running when the app ended
void forgetStoppedBakery();
bool bakeryReady();
std::string toolLabel(const std::string& tool);
std::string modelFile();                 // the image model of the settings (full path)
std::vector<std::string> models();       // image models in MODEL\SD (names relative to MODEL)
std::string vaeFile();                   // "" when none
Result generate(const Request& r, const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& progress);

// running another program (Bakery, 3D Curtain) that writes one result file
struct ToolRun { bool ok = false; std::string error, logFile; double seconds = 0; };
std::string quoteArg(const std::string& s);
ToolRun runTool(const std::string& exe, const std::string& args, const std::string& tag, const std::string& label, const std::string& expected,
                const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& progress, bool needsMemory = true);

// a small picture made with the built-in generator to see that it works
struct Test { bool running = false, ok = false; std::string stage, result; };
bool startTest(std::string& err);
void stopTest();
Test testState();
}
