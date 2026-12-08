#include "core/inkling.h"
#include "util/sys.h"
#include <algorithm>

namespace inkling {
namespace {
// JSON as the template writes it: keys in order, nothing between things
Json sorted(const Json& j) {
    Json o = j;
    if (o.t == Json::Obj) {
        std::stable_sort(o.o.begin(), o.o.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (auto& kv : o.o) kv.second = sorted(kv.second);
    } else if (o.t == Json::Arr) for (auto& v : o.a) v = sorted(v);
    return o;
}
Json arguments(const Json& call) {
    const Json& a = call.get("function").get("arguments");
    if (a.t != Json::Str) return a.t == Json::Obj ? a : Json::object();
    bool ok = false;
    const Json j = Json::parse(a.s, &ok);
    return ok && j.t == Json::Obj ? j : Json::object();
}
// the part of the pending bytes that ends on a whole UTF-8 character
std::string whole(std::string& pending, bool all) {
    size_t n = pending.size();
    if (!all && n) {
        size_t i = n - 1;
        while (i > 0 && ((unsigned char)pending[i] & 0xC0) == 0x80 && n - i < 4) i--;
        const unsigned char c = (unsigned char)pending[i];
        const size_t need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        if (n - i < need) n = i;
    }
    const std::string out = pending.substr(0, n);
    pending.erase(0, n);
    return out;
}
}

std::string effortFor(const std::string& word) {
    if (word == "none" || word == "off") return "0";
    if (word == "minimal") return "0.1";
    if (word == "low") return "0.2";
    if (word == "medium") return "0.7";
    if (word == "xhigh" || word == "max") return "0.99";
    return "0.9";
}

bool prompt(const qwen4::Tokenizer& tok, const Json& messages, const Json& tools, const std::string& effort, qwen4::Prompt& out, std::string& err) {
    const int user = tok.special("<|message_user|>"), model = tok.special("<|message_model|>"), system = tok.special("<|message_system|>"),
              toolRole = tok.special("<|message_tool|>"), text = tok.special("<|content_text|>"), image = tok.special("<|content_image|>"),
              pad = tok.special("<|unused_200054|>"), thinking = tok.special("<|content_thinking|>"), end = tok.special("<|end_message|>"),
              invoke = tok.special("<|content_invoke_tool_json|>"), xml = tok.special("<|content_xml|>"), endTurn = tok.special("<|content_model_end_sampling|>");
    if (user < 0 || model < 0 || system < 0 || end < 0 || text < 0 || endTurn < 0) { err = "this tokenizer is not Inkling's"; return false; }
    std::vector<int>& ids = out.ids;
    auto write = [&](const std::string& s) { tok.encode(s, ids); };

    if (!tools.a.empty()) {
        Json specs = Json::array();
        for (auto& t : tools.a) {
            const Json& f = t.has("function") ? t.get("function") : t;
            Json spec = Json::object();
            spec["description"] = f.str("description");
            spec["name"] = f.str("name");
            spec["parameters"] = f.get("parameters").t == Json::Obj ? f.get("parameters") : Json::object();
            spec["type"] = t.str("type", "function");
            specs.push(spec);
        }
        ids.push_back(system); write("tool_declare"); ids.push_back(xml);
        write(sorted(specs).dump());
        ids.push_back(end);
    }

    bool effortWritten = false;
    auto writeEffort = [&] {
        ids.push_back(system); ids.push_back(text);
        write("Thinking effort level: " + effort);
        ids.push_back(end);
        effortWritten = true;
    };

    for (auto& m : messages.a) {
        const std::string role = m.str("role");
        const int token = role == "user" ? user : role == "assistant" ? model : role == "system" ? system : role == "tool" ? toolRole : -1;
        if (token < 0) continue;
        if (!effortWritten && role != "system") writeEffort();

        std::string name = role == "assistant" || role == "tool" ? m.str("name") : std::string();
        if (role == "tool" && name.empty()) {                // the tool's name, from the call this answers
            const std::string id = m.str("tool_call_id");
            for (auto& earlier : messages.a)
                for (auto& call : earlier.get("tool_calls").a)
                    if (!id.empty() && call.str("id") == id) name += call.get("function").str("name");
        }
        auto head = [&](int content) { ids.push_back(token); if (!name.empty()) write(name); ids.push_back(content); };

        const std::string reasoning = role == "assistant" ? m.str("reasoning_content") : std::string();
        const bool calls = role == "assistant" && !m.get("tool_calls").a.empty();
        if (!reasoning.empty()) { head(thinking); write(reasoning); ids.push_back(end); }

        const Json& c = m.get("content");
        if (c.t == Json::Str) {
            if (!c.s.empty() || !(role == "assistant" && (calls || !reasoning.empty()))) { head(text); write(c.s); ids.push_back(end); }
        } else {
            for (auto& part : c.a) {
                if (part.t == Json::Str) { head(text); write(part.s); ids.push_back(end); }
                else if (part.str("type") == "image_url" && (role == "user" || role == "tool")) {
                    head(image); ids.push_back(pad); ids.push_back(end);
                    out.images.push_back(part.get("image_url").str("url"));
                } else if (part.str("type", "text") == "text") { head(text); write(part.str("text")); ids.push_back(end); }
            }
        }

        for (auto& call : m.get("tool_calls").a) {
            if (role != "assistant") break;
            const std::string fn = call.get("function").str("name");
            ids.push_back(model); write(fn); ids.push_back(invoke);
            std::string body = "{\"name\":";
            Json::esc(body, fn);
            body += ",\"args\":" + sorted(arguments(call)).dump() + "}";
            write(body);
            ids.push_back(end);
        }
        if (role == "assistant") ids.push_back(endTurn);
    }
    if (!effortWritten) writeEffort();
    return true;
}

Reader::Reader(const qwen4::Tokenizer& tok) : tok_(tok) {
    model_ = tok.special("<|message_model|>"); thinking_ = tok.special("<|content_thinking|>"); content_ = tok.special("<|content_text|>");
    invoke_ = tok.special("<|content_invoke_tool_json|>"); endMessage_ = tok.special("<|end_message|>");
    endTurn_ = tok.special("<|content_model_end_sampling|>"); endText_ = tok.special("<|endoftext|>");
}

void Reader::flush(bool all, std::string& text, std::string& reasoning) {
    const std::string s = whole(pending_, all);
    if (in_ == In::Thought) reasoning += s;
    else if (in_ == In::Text) text += s;
    else if (in_ == In::Call) call_ += s;          // a header only names the tool, which the call names again
}

void Reader::closeCall(std::string& text) {
    bool ok = false;
    const Json j = Json::parse(call_, &ok);
    if (ok && !j.str("name").empty()) {
        qwen4::Call c;
        c.name = j.str("name");
        c.arguments = j.get("args").t == Json::Obj ? j.get("args").dump() : "{}";
        calls.push_back(c);
    } else text += call_;
    call_.clear();
}

void Reader::add(int id, std::string& text, std::string& reasoning, bool& toolStarted) {
    if (id == model_ || id == endTurn_ || id == endText_) { flush(true, text, reasoning); in_ = In::Header; return; }
    if (id == thinking_) { flush(true, text, reasoning); in_ = In::Thought; return; }
    if (id == content_) { flush(true, text, reasoning); in_ = In::Text; return; }
    if (id == invoke_) { flush(true, text, reasoning); in_ = In::Call; call_.clear(); toolStarted = true; return; }
    if (id == endMessage_) {
        flush(true, text, reasoning);
        if (in_ == In::Call) closeCall(text);
        in_ = In::Header;
        return;
    }
    const std::string& b = tok_.bytes(id);
    if (b.size() > 3 && b.compare(0, 2, "<|") == 0 && b.compare(b.size() - 2, 2, "|>") == 0 && tok_.special(b) == id) return;
    pending_ += b;
    flush(false, text, reasoning);
}

void Reader::finish(std::string& text, std::string& reasoning) {
    flush(true, text, reasoning);
    if (in_ == In::Call) {                          // cut off inside a call: use it only when it is whole
        bool ok = false;
        Json::parse(call_, &ok);
        if (ok) closeCall(text);
        call_.clear();
    }
}

}  // namespace inkling
