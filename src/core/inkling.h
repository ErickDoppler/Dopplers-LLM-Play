// Inkling-2's chat format for the STRATA engine, which only knows token numbers: the prompt as the model's chat
// template writes it, and the reading of its answer (thinking, text, tool calls). The tokenizer is the one in
// qwen4.h; it follows the word-splitting rule named in the tokenizer file. Control tokens come from the format
// only, never from text the user or a file brought in.
#pragma once
#include "core/qwen4.h"

namespace inkling {

// messages and tools in the OpenAI shape the rest of the app uses. effort: see effortFor.
bool prompt(const qwen4::Tokenizer& tok, const Json& messages, const Json& tools, const std::string& effort, qwen4::Prompt& out, std::string& err);

// the app's word for how long to think -> the number Inkling reads
std::string effortFor(const std::string& word);

// Reads the answer token by token. The model writes its own message headers.
class Reader {
public:
    Reader(const qwen4::Tokenizer& tok);
    void add(int id, std::string& text, std::string& reasoning, bool& toolStarted);
    void finish(std::string& text, std::string& reasoning);
    std::vector<qwen4::Call> calls;
private:
    enum class In { Header, Thought, Text, Call };
    void flush(bool all, std::string& text, std::string& reasoning);
    void closeCall(std::string& text);
    const qwen4::Tokenizer& tok_;
    In in_ = In::Header;
    std::string pending_, call_;
    int model_, thinking_, content_, invoke_, endMessage_, endTurn_, endText_;
};

}
