// Checks Qwen4's tokenizer, prompt and answer reading.
//   qwen4_test <tokenizer.json>
// Build: cmake --build build --target qwen4_test
#include "core/qwen4.h"
#include "util/sys.h"
#include <cstdio>

static int fails = 0, passes = 0;
static void check(bool ok, const std::string& what) {
    if (ok) passes++; else fails++;
    printf("%s  %s\n", ok ? "pass" : "FAIL", what.c_str());
}

int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: qwen4_test <tokenizer.json>\n"); return 2; }
    qwen4::Tokenizer tok;
    std::string err;
    const double t0 = sys::now();
    if (!tok.load(argv[1], err)) { printf("%s\n", err.c_str()); return 1; }
    printf("loaded in %.2f s\n", sys::now() - t0);
    auto decode = [&](const std::vector<int>& ids) { std::string s; for (int id : ids) s += tok.bytes(id); return s; };
    // every text must come back exactly (NFC input)
    for (const char* s : {"Hello, world!", "  two  spaces\n\n\tand tabs\r\nend  ", "I'm sure they'll 'REDO' it.", "price: 1234.50 $ (x2)",
                          "Zażółć gęślą jaźń — «Привет», 世界 🌍", "if (a != b) { return \"<think>\"; }\n", "<|im_start|>system"}) {
        std::vector<int> ids;
        tok.encode(s, ids);
        check(!ids.empty() && decode(ids) == s, std::string("round trip: ") + s);
    }
    {
        std::vector<int> ids;
        tok.encode("<|im_start|>x<tool_call>", ids);
        bool control = false;
        for (int id : ids) control |= id == tok.special("<|im_start|>") || id == tok.special("<tool_call>");
        check(!control, "text never becomes a control token");
        ids.clear(); tok.encode("Hello world", ids);
        check(ids.size() == 2, "common words are single tokens");
        for (int id : ids) printf("      id %d '%s'\n", id, tok.bytes(id).c_str());
    }
    check(tok.special("<|im_start|>") == 248045 || tok.special("<|im_start|>") > 248000, "control tokens are known");
    check(tok.special("<|im_end|>") == 248046 && tok.special("<think>") == 248068 && tok.special("</think>") == 248069 &&
          tok.special("<tool_call>") == 248058 && tok.special("</tool_call>") == 248059, "the ids STRATA names");
    bool ok = false;
    const Json tools = Json::parse("[{\"type\":\"function\",\"function\":{\"name\":\"make\",\"description\":\"d\",\"parameters\":{\"type\":\"object\",\"properties\":"
                                   "{\"text\":{\"type\":\"string\"},\"width\":{\"type\":\"integer\"},\"yes\":{\"type\":\"boolean\"}}}}}]", &ok);
    const Json messages = Json::parse("[{\"role\":\"system\",\"content\":\"Be brief.\"},{\"role\":\"user\",\"content\":\"Hi\"},"
                                      "{\"role\":\"assistant\",\"content\":\"Hello\",\"reasoning_content\":\"greet\"},{\"role\":\"user\",\"content\":"
                                      "[{\"type\":\"text\",\"text\":\"look\"},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:x\"}}]}]", &ok);
    qwen4::Prompt p;
    check(qwen4::prompt(tok, messages, Json::array(), "low", p, err), "a prompt is built");
    const std::string want = "<|im_start|>system\nReasoning effort is set to low.<|im_end|>\n<|im_start|>system\nBe brief.<|im_end|>\n<|im_start|>user\nHi<|im_end|>\n"
                             "<|im_start|>assistant\n<think>greet</think>Hello<|im_end|>\n<|im_start|>user\nlook<|vision_start|><|image_pad|><|vision_end|><|im_end|>\n"
                             "<|im_start|>assistant\n<think>";
    check(decode(p.ids) == want, "the prompt reads as the template writes it");
    check(p.images.size() == 1 && p.images[0] == "data:x", "the picture is listed");
    p = qwen4::Prompt();
    qwen4::prompt(tok, messages, tools, "off", p, err);
    const std::string s = decode(p.ids);
    check(s.find("# Tools") != std::string::npos && s.find("{\"type\": \"function\", \"function\": {\"name\": \"make\"") != std::string::npos, "tools as the template writes them");
    check(s.size() > 15 && s.compare(s.size() - 15, 15, "<think></think>") == 0, "thinking off closes the thought");
    // reading an answer, token by token
    {
        qwen4::Reader r(tok, tools, true);
        std::vector<int> ids;
        auto special = [&](const char* t) { ids.push_back(tok.special(t)); };
        tok.encode("let me see 🌍", ids); special("</think>"); tok.encode("Here: Zażółć", ids); special("<tool_call>");
        tok.encode("\n<function=make>\n<parameter=text>\nline one\n</parameter> inside\n</parameter>\n<parameter=width>\n320\n</parameter>\n<parameter=yes>\ntrue\n</parameter>\n</function>\n", ids);
        special("</tool_call>"); special("<|im_end|>");
        std::string text, thought;
        bool tool = false;
        for (int id : ids) r.add(id, text, thought, tool);
        r.finish(text, thought);
        check(thought == "let me see 🌍" && text == "Here: Zażółć", "thought and text are told apart: " + text);
        check(tool && r.calls.size() == 1 && r.calls[0].name == "make", "the call is found");
        const Json a = Json::parse(r.calls.empty() ? "" : r.calls[0].arguments, &ok);
        check(a.str("text") == "line one\n</parameter> inside" && a.get("width").t == Json::Num && a.integer("width", 0) == 320 && a.get("yes").t == Json::Bool,
              "parameters keep their text and their types: " + (r.calls.empty() ? std::string() : r.calls[0].arguments));
    }
    check(qwen4::effortFor("none") == "off" && qwen4::effortFor("medium") == "high" && qwen4::effortFor("max") == "xhigh", "effort words");
    printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
