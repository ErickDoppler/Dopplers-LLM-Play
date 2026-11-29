// Reads the few header values of a .gguf file that the context sizing needs.
#pragma once
#include <map>
#include <string>

struct GgufInfo {
    bool ok = false;
    std::string arch, name;
    unsigned long long contextLength = 0, layers = 0, headKv = 0, keyLen = 0, valueLen = 0;
    std::map<int, unsigned long long> expertBytes;   // mixture-of-experts models: size of the expert weights of each layer
    // Upper estimate of key/value cache memory for one token, bytes (16-bit cache, every layer keeps everything).
    unsigned long long kvBytesPerToken() const;
};

GgufInfo readGguf(const std::string& path);
