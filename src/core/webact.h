// What the assistant does with the browser panel: open and read pages, click and type, run page code, look at the
// network traffic, send a request again, and record and replay scenarios. A scenario is a small JSON file among the
// chat's artifacts: {"llmplayScenario":1,"name":..,"goal":..,"steps":[{"do":"open","url":..},...]}.
// Permissions: with the setting "ask" each site is asked once per chat; page code once per chat; sending a request
// again and clicks that buy, send or delete something always.
#pragma once
#include <string>
#include "core/agent.h"

namespace webact {
bool offered();                                    // the setting is not "off" and there is a window
void addTools(Json& tools);
bool owns(const std::string& name);
ToolResult run(AgentContext& c, const std::string& name, const Json& args);
std::string prompt();                              // what the model is told about the browser
// the record button of the panel
void startRecording();
// "" and err when nothing was recorded; else the path relative to the owner's folder
std::string stopRecording(const std::string& owner, const std::string& name, std::string& err);
}
