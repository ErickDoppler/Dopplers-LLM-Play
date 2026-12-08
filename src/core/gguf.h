// Reads the architecture from the header of a .gguf file: it says whether an engine here can run the model.
#pragma once
#include <string>

struct GgufInfo {
    bool ok = false;
    std::string arch;
};

GgufInfo readGguf(const std::string& path);
