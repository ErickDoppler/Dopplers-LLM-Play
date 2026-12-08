// Qwen4's chat format for the STRATA engine, which only knows token numbers: the tokenizer (byte-level BPE from
// tokenizer.json), the prompt (as the model's chat template writes it) and the reading of its answer (thinking, text,
// tool calls). The template is followed piece by piece: control tokens come from the template only, never from text
// the user or a file brought in.
#pragma once
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>
#include "util/json.h"

namespace qwen4 {

class Tokenizer {
public:
    bool load(const std::string& tokenizerJson, std::string& err);
    bool loaded() const { return !vocab_.empty(); }
    // plain text: nothing in it can become a control token
    void encode(const std::string& text, std::vector<int>& out) const;
    int special(const std::string& token) const;           // -1 when there is no such control token
    // the bytes one token stands for (may be part of a UTF-8 character)
    const std::string& bytes(int id) const;
private:
    void word(const std::string& piece, std::vector<int>& out) const;
    std::unordered_map<std::string, int> vocab_, specials_, ranks_;
    std::vector<std::string> bytes_;
    std::string byteChar_[256];
    mutable std::unordered_map<std::string, std::vector<int>> cache_;
    bool cased_ = false, normalised_ = true;
};

struct Prompt {
    std::vector<int> ids;
    std::vector<std::string> images;      // data URLs of the pictures, in the order of their places
};
// messages and tools in the OpenAI shape the rest of the app uses. effort: off, low, high or xhigh.
// An assistant message's "reasoning_content" is written back, so that the engine can keep what it has read.
bool prompt(const Tokenizer& tok, const Json& messages, const Json& tools, const std::string& effort, Prompt& out, std::string& err);

// the app's word for how long to think -> Qwen4's
std::string effortFor(const std::string& word);

struct Call { std::string name, arguments; };            // arguments: a JSON object
// Reads the answer token by token.
class Reader {
public:
    // thinking: the prompt ended inside <think>
    Reader(const Tokenizer& tok, const Json& tools, bool thinking);
    // text and reasoning get what became readable with this token
    void add(int id, std::string& text, std::string& reasoning, bool& toolStarted);
    void finish(std::string& text, std::string& reasoning);
    std::vector<Call> calls;
private:
    enum class In { Thought, Text, Call };
    std::string whole(std::string& pending, bool all);
    const Tokenizer& tok_;
    Json tools_;
    In in_;
    std::string pending_, call_;
    int think_, thinkEnd_, callStart_, callEnd_, end_, endText_;
};

// the call text between <tool_call> and </tool_call>
bool parseCall(const std::string& body, const Json& tools, Call& out);

}
