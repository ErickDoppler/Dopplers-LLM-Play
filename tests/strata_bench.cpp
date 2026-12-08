// Runs STRATA's Qwen4 engine through the app's own tokenizer, prompt builder and protocol client.
//   strata_bench <strata-q4-lite.exe> <pack folder> <pack.strata> speed|check [more engine options]
// speed: greedy answers to the same three questions, with tokens per second. check: does it all work.
// "@mtp" among the options stands for the draft file, "@vision" for the picture file.
// Build: cmake --build build --target strata_bench
#include "core/qwen4.h"
#include "core/strata.h"
#include "util/sys.h"
#include <cstdio>

namespace {
qwen4::Tokenizer tok;
strata::Process engine;
std::atomic<bool> never{false};

struct Answer { std::string text, thought; std::vector<qwen4::Call> calls; strata::Stats st; };

Answer ask(const Json& messages, const Json& tools, const std::string& effort, int most,
           const std::vector<std::string>& images = {}) {
    Answer a;
    qwen4::Prompt p;
    std::string err;
    if (!qwen4::prompt(tok, messages, tools, effort, p, err)) { a.st.error = err; return a; }
    qwen4::Reader reader(tok, tools, effort != "off");
    strata::Sampling s;
    s.temperature = 0;
    a.st = engine.generate(p.ids, images, most, s, never,
        [&](int id) { std::string t, r; bool tool = false; reader.add(id, t, r, tool); a.text += t; a.thought += r; },
        [](int, int) {});
    std::string t, r;
    reader.finish(t, r);
    a.text += t; a.thought += r;
    a.calls = reader.calls;
    return a;
}

Json message(const char* role, const std::string& content) {
    Json m = Json::object();
    m["role"] = role;
    m["content"] = content;
    return m;
}
Json one(const std::string& question) { Json m = Json::array(); m.push(message("user", question)); return m; }

void report(const char* name, const Answer& a) {
    const strata::Stats& s = a.st;
    printf("RESULT %-8s prompt %6d (kept %6d) %8.0f ms %7.0f t/s | answer %4d %8.0f ms %6.1f t/s | drafts %d/%d | %s %s\n", name,
           s.prompt, s.reused, s.promptMs, s.promptMs > 0 ? (s.prompt - s.reused) * 1000.0 / s.promptMs : 0, s.generated, s.decodeMs,
           s.decodeMs > 0 ? (s.generated - 1) * 1000.0 / s.decodeMs : 0, s.draftsTaken, s.draftsOffered, s.finish.c_str(), s.error.c_str());
    fflush(stdout);
}
void show(const char* name, const std::string& text) { printf("---- %s ----\n%s\n", name, text.substr(0, 700).c_str()); fflush(stdout); }

// a program the model has to write out again with one change: text that repeats what it was given
std::string program() {
    std::string c = "struct Counter {\n";
    for (int i = 0; i < 24; i++) {
        const std::string n = std::to_string(i);
        c += "    int value" + n + " = " + n + ";\n    void add" + n + "(int amount) { value" + n + " += amount; }\n";
    }
    return c + "};\n";
}
}

int main(int argc, char** argv) {
    if (argc < 5) { printf("usage: strata_bench <engine.exe> <pack folder> <pack> speed|check [options]\n"); return 2; }
    const std::string exe = argv[1], dir = argv[2], pack = argv[3], mode = argv[4];
    std::string err, ple, mtp, vision;
    std::vector<std::string> files;
    sys::listFiles(dir, files, 0);
    for (auto& f : files) {
        const std::string l = sys::lower(f);
        if (l.size() > 5 && l.find("-ple-") != std::string::npos && l.find(".gguf") == l.size() - 5) ple = sys::join(dir, f);
        if (l.find("-mtp.strata") != std::string::npos && l.find(".ok") == std::string::npos) mtp = sys::join(dir, f);
        if (l.find("-vision.strata") != std::string::npos && l.find(".ok") == std::string::npos) vision = sys::join(dir, f);
    }
    if (!tok.load(sys::join(dir, "tokenizer\\tokenizer.json"), err)) { printf("%s\n", err.c_str()); return 1; }
    std::vector<std::string> args = {"--serve", "--model", sys::join(dir, pack), "--ple-gguf", ple, "--device", "0"};
    for (int i = 5; i < argc; i++) {
        const std::string a = argv[i];
        args.push_back(a == "@mtp" ? mtp : a == "@vision" ? vision : a);
    }
    const double t0 = sys::now();
    if (!engine.start(exe, args, "strata_bench_engine.log", nullptr, never, err)) { printf("FAIL start: %s\n", err.c_str()); return 1; }
    printf("ready in %.0f s, context %d\nINFO %s\n", sys::now() - t0, engine.context(), engine.info().c_str());
    fflush(stdout);

    if (mode == "speed") {
        ask(one("Name five European rivers and say one thing about each."), Json::array(), "off", 200);   // warm up
        report("chat", ask(one("Explain in detail how a household refrigerator keeps food cold."), Json::array(), "off", 400));
        const Answer code = ask(one("Here is a program:\n\n" + program() + "\nWrite the whole program again, unchanged except that the struct "
                                    "is named Tally. Code only."), Json::array(), "off", 900);
        report("code", code);
        std::string source, part;
        for (const char* f : {"src\\core\\engine.cpp", "src\\core\\chats.cpp"})
            if (sys::readFile(f, part)) source += part;
        const std::string longText = source.substr(0, 48000);
        report("long", ask(one("Read this source code.\n\n" + longText + "\n\nIn one sentence: what is it for?"), Json::array(), "off", 80));
    } else {
        Json m = one("What is 17 * 23? Answer with the number and one short sentence.");
        Answer a = ask(m, Json::array(), "high", 600);
        report("think", a);
        show("thought", a.thought);
        show("answer", a.text);
        Json reply = message("assistant", a.text);
        reply["reasoning_content"] = a.thought;
        m.push(reply);
        m.push(message("user", "Now add 9 to it."));
        a = ask(m, Json::array(), "high", 600);
        report("turn2", a);
        show("answer", a.text);

        bool ok = false;
        const Json tools = Json::parse("[{\"type\":\"function\",\"function\":{\"name\":\"make_image\",\"description\":\"Makes a picture.\",\"parameters\":"
            "{\"type\":\"object\",\"properties\":{\"prompt\":{\"type\":\"string\"},\"negative\":{\"type\":\"string\"},\"width\":{\"type\":\"integer\"},"
            "\"height\":{\"type\":\"integer\"}},\"required\":[\"prompt\"]}}}]", &ok);
        a = ask(one("Make an icon of a gear, 320 by 320, with no text in it."), tools, "low", 600);
        report("tool", a);
        show("text", a.text);
        for (auto& c : a.calls) printf("CALL %s %s\n", c.name.c_str(), c.arguments.c_str());

        if (sys::exists("test-picture.png")) {
            Json pm = Json::parse("[{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"What do you see? Name shapes, colours and any number.\"},"
                                  "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:x\"}}]}]", &ok);
            char cwd[MAX_PATH];
            GetCurrentDirectoryA(MAX_PATH, cwd);
            a = ask(pm, Json::array(), "off", 200, {sys::join(cwd, "test-picture.png")});
            report("picture", a);
            show("answer", a.text);
        }
    }
    engine.stop();
    return 0;
}
