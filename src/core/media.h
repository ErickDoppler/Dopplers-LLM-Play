// Music, sound effects, speech and video through Dopplers Bakery; 3D models through Doppler's 3D Curtain (d3c).
// Both are separate programs the owner points to in the settings; they are run through their command lines.
// Anonymous visitors do not get these tools.
#pragma once
#include <string>
#include "core/agent.h"
#include "util/json.h"

namespace media {

struct Features {
    bool checking = false;               // Bakery is still being asked which models it has
    bool picture = false, audio = false, speech = false, video = false;
    bool mesh = false, model3d = false;  // 3D from a picture (needs the shape model), and work on 3D files
    std::string bakeryNote, curtainNote;
};
Features features();                     // cached; asks Bakery again when its program or settings change
void refresh();

bool owns(const std::string& tool);      // is this one of the media tools?
void addTools(Json& list, bool trusted, bool anonymous);
ToolResult run(AgentContext& c, const std::string& name, const Json& arguments);
// did the user name a length ("30 seconds", "2 min") or a picture size ("1280x768", "720p")?
bool askedForLength(const std::string& text);
bool askedForSize(const std::string& text);
void shutdown();
}
