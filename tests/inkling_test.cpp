// Prints the token numbers of Inkling prompts, one line per case, to compare them with a reference.
//   inkling_test <tokenizer.json> <cases.json>     cases: [{"messages":[...],"tools":[...],"effort":"high"}, ...]
// Build: cmake --build build --target inkling_test
#include "core/inkling.h"
#include "util/sys.h"
#include <cstdio>

int main(int argc, char** argv) {
    if (argc < 3) { printf("usage: inkling_test <tokenizer.json> <cases.json>\n"); return 2; }
    qwen4::Tokenizer tok;
    std::string err, text;
    if (!tok.load(argv[1], err)) { printf("%s\n", err.c_str()); return 1; }
    bool ok = false;
    if (!sys::readFile(argv[2], text)) { printf("no cases\n"); return 1; }
    const Json cases = Json::parse(text, &ok);
    if (!ok) { printf("cases cannot be read\n"); return 1; }
    for (auto& c : cases.a) {
        qwen4::Prompt p;
        if (!inkling::prompt(tok, c.get("messages"), c.get("tools"), inkling::effortFor(c.str("effort")), p, err)) { printf("%s\n", err.c_str()); return 1; }
        for (size_t i = 0; i < p.ids.size(); i++) printf("%s%d", i ? "," : "", p.ids[i]);
        printf("\n");
    }
    return 0;
}
