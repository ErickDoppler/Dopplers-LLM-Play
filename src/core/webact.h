// What the assistant does with the browser panel: open and read pages, click and type, run page code, look at the
// network traffic, send a request again, and record and replay scenarios. A scenario is a small JSON file among the
// chat's artifacts: {"llmplayScenario":1,"name":..,"goal":..,"steps":[{"do":"open","url":..},...]}.
// Permissions: with the setting "ask" each site is asked once per chat; page code once per chat; sending a request
// again and clicks that buy, send or delete something always.
#pragma once
#include <atomic>
#include <string>
#include <vector>
#include "core/agent.h"

namespace webact {
bool offered();                                    // the setting is not "off" and there is a window
void addTools(Json& tools);
bool owns(const std::string& name);
ToolResult run(AgentContext& c, const std::string& name, const Json& args);
std::string prompt();                              // what the model is told about the browser
// ---------------- runs without questions: schedules and test reports
// what a saved scenario would do, to be approved before it runs alone
struct Plan {
    bool ok = false;
    std::string why, name, hash;                   // hash: of the file, so that a changed one does not run
    std::vector<std::string> sites, code, cautions;
};
Plan plan(const std::string& owner, const std::string& name);
std::string summary(const Plan& p);                // for the permission question
struct Run {
    std::string what, why, shot;                   // shot: a JPEG in base64, "" when none could be taken
    int state = -1;                                // 1 done, 0 failed, -1 not run
};
struct Outcome {
    bool ok = false;
    std::string why, name, page, url;              // page: the text of the last page
    std::vector<Run> steps;
    double seconds = 0;
};
// replays it in a tab of its own, only on the approved sites; anything that would be asked stops the run
Outcome unattended(const std::string& owner, const std::string& name, const std::string& hash, const std::vector<std::string>& sites,
                   const std::atomic<bool>* cancel, bool shots);
// writes artifacts/<name>.report-<time>.html; "" when it cannot
std::string writeReport(const std::string& owner, const std::string& name, const Outcome& o);
bool running();                                    // such a run is going on

// the record button of the panel
void startRecording();
// "" and err when nothing was recorded; else the path relative to the owner's folder
std::string stopRecording(const std::string& owner, const std::string& name, std::string& err);
}
