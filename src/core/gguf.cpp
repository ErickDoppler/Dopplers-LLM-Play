#include "core/gguf.h"
#include "util/sys.h"
#include <cstdint>
#include <cstdio>

namespace {
// a length-prefixed string of at most 1 MB
bool text(FILE* f, std::string& s) {
    uint64_t n = 0;
    if (fread(&n, sizeof n, 1, f) != 1 || n > (1u << 20)) return false;
    s.assign((size_t)n, 0);
    return !n || fread(&s[0], 1, (size_t)n, f) == n;
}
}

// The architecture is the first value of the header in the files this app meets; any value before it must be a string.
GgufInfo readGguf(const std::string& path) {
    GgufInfo g;
    FILE* f = _wfopen(sys::widen(path).c_str(), L"rb");
    if (!f) return g;
    char magic[4] = {};
    uint32_t version = 0;
    uint64_t tensors = 0, values = 0;
    if (fread(magic, 1, 4, f) == 4 && std::string(magic, 4) == "GGUF" && fread(&version, 4, 1, f) == 1 && version >= 2 &&
        fread(&tensors, 8, 1, f) == 1 && fread(&values, 8, 1, f) == 1) {
        for (uint64_t i = 0; i < values && g.arch.empty(); i++) {
            std::string key, value;
            uint32_t type = 0;
            if (!text(f, key) || fread(&type, 4, 1, f) != 1) break;
            if (type == 8) { if (!text(f, value)) break; }
            else if (type == 4 || type == 5 || type == 6) { if (_fseeki64(f, 4, SEEK_CUR)) break; }
            else break;
            if (key == "general.architecture") g.arch = value;
        }
    }
    fclose(f);
    g.ok = !g.arch.empty();
    return g;
}
