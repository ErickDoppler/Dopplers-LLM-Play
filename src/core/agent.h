// The tools the model can call, and the permission rules around them:
//  * files: only inside the chat's project folder; reading is free, every change is asked
//    (the user may allow all edits of one chat);
//  * commands, deleting, the web, downloads and the use of a tool: always asked;
//  * web users get one tool only: save a file they can download.
#pragma once
#include <atomic>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "core/images.h"
#include "util/json.h"

struct Ask {
    std::string title, detail, warning;
    std::string inputLabel, input;                               // a path or folder the user may type ("" label: no field)
    std::vector<std::pair<std::string, std::string>> buttons;    // id, label; "deny" is always understood
    bool open = false;                   // the chat owner may answer from the web too (a choice, not a permission)
};
struct Answer { std::string choice = "deny", value; };

struct AgentContext {
    std::string model;                  // the language model of this answer
    std::string owner;
    bool trusted = false;                // the app's own window: may touch this PC (with permission)
    std::string project;                 // "" when no folder is set
    bool* allowEdits = nullptr;          // "allow all edits in this chat"
    std::string chat;
    std::set<std::string>* browserAllowed = nullptr;   // sites the browser may act on in this chat, "*" all, "js" page code
    const std::atomic<bool>* cancel = nullptr;
    std::function<Answer(const Ask&)> ask;
    std::function<void(const std::string&)> progress;
    std::function<void(const std::string&)> artifact;            // path relative to the owner's folder
    size_t outputLimit = 16000;          // longest tool result given to the model, bytes
    // pictures
    std::string* imageTool = nullptr;    // the generator chosen for this chat
    std::string userText;                // the message the answer belongs to
    std::string lastPicture;             // full path of the newest picture of the chat, "" when none
    std::vector<std::string> files;      // full paths of the chat's files, oldest first
    std::function<bool(std::string&)> imageAllowed;
    std::function<void()> imageCounted;
};

struct ToolResult {
    std::string text;                    // for the model
    std::string title;                   // one line shown in the chat
    std::string shown;                   // details shown in the chat
    bool ok = true;
    Json image;                          // set when a picture was made: how, so that it can be made again
    Json docs;                           // documents the user can open from this step: [{path (in the project), place}]
};

namespace agent {
Json toolList(bool trusted, bool anonymous = false);             // the "tools" value of a chat request
std::string systemPrompt(bool trusted, const std::string& project);
ToolResult run(AgentContext& c, const std::string& name, const std::string& arguments);
// makes a picture as described (used by the model's tool and by "make it again")
ToolResult picture(AgentContext& c, images::Request request, const std::string& asked);
// picks the picture generator (asking the owner of the chat when needed); false: result says why not
bool chooseTool(AgentContext& c, std::string& tool, ToolResult& result);
// "" when the folder may be a project folder, else why not; full receives the cleaned path
std::string checkProject(const std::string& path, std::string& full);
// the full path of a file inside the project folder, "" when it is not inside
std::string projectFile(const std::string& project, const std::string& path);
Json allowedToolsJson();                                          // [{name,path}]
void forgetTool(const std::string& name);
}
