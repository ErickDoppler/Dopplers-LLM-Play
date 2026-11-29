#include "core/gguf.h"
#include "util/sys.h"
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <vector>

unsigned long long GgufInfo::kvBytesPerToken() const {
    // Inkling-2 looped: only 4 of 24 layers keep everything (8 applications with the loop), measured 32 KiB per token
    if (arch == "inkling2_loop") return 32768;
    unsigned long long k = layers * headKv * (keyLen + valueLen) * 2;
    return k ? k : 100000;
}

namespace {
struct Reader {
    FILE* f; bool ok = true;
    template <class T> T get() { T v{}; if (fread(&v, sizeof v, 1, f) != 1) ok = false; return v; }
    std::string str() {
        uint64_t n = get<uint64_t>();
        if (!ok || n > (1u << 20)) { ok = false; return ""; }
        std::string s((size_t)n, 0);
        if (n && fread(&s[0], 1, (size_t)n, f) != n) ok = false;
        return s;
    }
    void skip(uint64_t n) { if (_fseeki64(f, (long long)n, SEEK_CUR) != 0) ok = false; }
    // value of the given GGUF type as a number (strings and arrays are skipped, arrays give their largest number)
    unsigned long long value(uint32_t type, std::string* s) {
        switch (type) {
        case 0: case 7: return get<uint8_t>();
        case 1: return (unsigned long long)get<int8_t>();
        case 2: return get<uint16_t>();
        case 3: return (unsigned long long)get<int16_t>();
        case 4: return get<uint32_t>();
        case 5: return (unsigned long long)get<int32_t>();
        case 6: get<float>(); return 0;
        case 8: { std::string v = str(); if (s) *s = v; return 0; }
        case 10: return get<uint64_t>();
        case 11: return (unsigned long long)get<int64_t>();
        case 12: get<double>(); return 0;
        case 9: {
            uint32_t t = get<uint32_t>(); uint64_t n = get<uint64_t>();
            static const int size[] = {1, 1, 2, 2, 4, 4, 4, 1, 0, 0, 8, 8, 8};
            unsigned long long best = 0;
            if (t < 13 && size[t] && n > 4096) { skip(n * size[t]); return 0; }
            if (t == 9) { ok = false; return 0; }
            for (uint64_t i = 0; i < n && ok; i++) { unsigned long long v = value(t, nullptr); if (v > best) best = v; }
            return best;
        }
        default: ok = false; return 0;
        }
    }
};
}

GgufInfo readGguf(const std::string& path) {
    GgufInfo g;
    FILE* f = _wfopen(sys::widen(path).c_str(), L"rb");
    if (!f) return g;
    Reader r{f};
    char magic[4] = {};
    if (fread(magic, 1, 4, f) != 4 || std::string(magic, 4) != "GGUF") { fclose(f); return g; }
    uint32_t version = r.get<uint32_t>(); uint64_t tensors = r.get<uint64_t>(); uint64_t kvs = r.get<uint64_t>();
    unsigned long long embedding = 0, heads = 0;
    for (uint64_t i = 0; i < kvs && r.ok && version >= 2; i++) {
        std::string key = r.str(); uint32_t type = r.get<uint32_t>();
        std::string s; unsigned long long v = r.value(type, &s);
        auto ends = [&](const char* suffix) { std::string x = g.arch + suffix; return !g.arch.empty() && key == x; };
        if (key == "general.architecture") g.arch = s;
        else if (key == "general.name") g.name = s;
        else if (ends(".context_length")) g.contextLength = v;
        else if (ends(".block_count")) g.layers = v;
        else if (ends(".embedding_length")) embedding = v;
        else if (ends(".attention.head_count")) heads = v;
        else if (ends(".attention.head_count_kv")) g.headKv = v;
        else if (ends(".attention.key_length")) g.keyLen = v;
        else if (ends(".attention.value_length")) g.valueLen = v;
    }
    // the tensor list: a tensor ends where the next one begins
    std::vector<std::pair<uint64_t, int>> starts;          // offset, layer of an expert tensor or -1
    for (uint64_t i = 0; i < tensors && i < 100000 && r.ok && version >= 2; i++) {
        const std::string name = r.str();
        const uint32_t dims = r.get<uint32_t>();
        if (dims > 8) { r.ok = false; break; }
        r.skip(8ull * dims + 4);
        const uint64_t offset = r.get<uint64_t>();
        int layer = -1;
        if (name.rfind("blk.", 0) == 0 && name.find("_exps") != std::string::npos) layer = atoi(name.c_str() + 4);
        starts.push_back({offset, layer});
    }
    if (r.ok && !starts.empty()) {
        const long long header = _ftelli64(f);
        _fseeki64(f, 0, SEEK_END);
        const long long data = _ftelli64(f) - header;
        std::sort(starts.begin(), starts.end());
        for (size_t i = 0; i < starts.size(); i++) {
            const uint64_t end = i + 1 < starts.size() ? starts[i + 1].first : (uint64_t)data;
            if (starts[i].second >= 0 && end > starts[i].first) g.expertBytes[starts[i].second] += end - starts[i].first;
        }
    }
    fclose(f);
    if (!g.headKv) g.headKv = heads;
    if (!g.keyLen && heads) g.keyLen = embedding / heads;
    if (!g.valueLen) g.valueLen = g.keyLen;
    g.ok = !g.arch.empty();
    return g;
}
