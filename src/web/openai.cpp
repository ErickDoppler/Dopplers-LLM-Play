#include "web/openai.h"
#include "core/chats.h"
#include "core/engine.h"
#include "core/settings.h"
#include "util/json.h"
#include "util/sys.h"
#include <atomic>
#include <algorithm>

namespace openai {
namespace {

bool put(Stream& s, const std::string& data) { return s.write(data.data(), data.size()); }

void send(Stream& s, int code, const Json& j) {
    const std::string body = j.dump();
    const char* text = code == 200 ? "OK" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 413 ? "Payload Too Large"
                     : code == 500 ? "Internal Server Error" : "Not Found";
    put(s, "HTTP/1.1 " + std::to_string(code) + " " + text + "\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: " +
           std::to_string(body.size()) + "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" + body);
}

// how much of s ends on a whole character: the rest waits for the next piece
size_t whole(const std::string& s) {
    size_t i = s.size(), back = 0;
    while (i > 0 && back < 4) {
        const unsigned char c = (unsigned char)s[--i];
        back++;
        if ((c & 0xC0) == 0x80) continue;
        const size_t need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        return need > back ? i : s.size();
    }
    return s.size();
}

// the request's messages as the engine takes them
bool messagesOf(const Json& in, Json& out, std::string& err) {
    out = Json::array();
    for (auto& m : in.a) {
        std::string role = m.str("role");
        if (role == "developer") role = "system";
        if (role != "system" && role != "user" && role != "assistant" && role != "tool") { err = "unknown role: " + role; return false; }
        Json o = Json::object(); o["role"] = role;
        const Json& c = m.get("content");
        if (c.t == Json::Arr) {
            Json parts = Json::array();
            std::string text;
            bool pictures = false;
            for (auto& p : c.a) {
                if (p.str("type") == "text") { text += p.str("text"); parts.push(p); }
                else if (p.str("type") == "image_url" && p.get("image_url").str("url").rfind("data:", 0) == 0) { pictures = true; parts.push(p); }
                else { err = "content parts are text, or image_url with a data: address"; return false; }
            }
            if (pictures) o["content"] = parts; else o["content"] = text;
        } else o["content"] = c.asStr();
        if (role == "assistant") {
            if (!m.str("reasoning_content").empty()) o["reasoning_content"] = m.str("reasoning_content");
            if (!m.get("tool_calls").a.empty()) o["tool_calls"] = m.get("tool_calls");
        }
        if (role == "tool") o["tool_call_id"] = m.str("tool_call_id");
        out.push(o);
    }
    if (out.a.empty()) { err = "messages is empty"; return false; }
    return true;
}

Json callsOf(const Reply& r, bool numbered) {
    Json calls = Json::array();
    int n = 0;
    for (auto& t : r.calls) {
        Json fn = Json::object(); fn["name"] = t.name; fn["arguments"] = sys::toUtf8(t.args);
        Json o = Json::object(); o["id"] = t.id.empty() ? "call_" + sys::randomHex(8) : t.id; o["type"] = "function"; o["function"] = fn;
        if (numbered) o["index"] = n++;
        calls.push(o);
    }
    return calls;
}

Json usageOf(const Reply& r) {
    Json u = Json::object();
    u["prompt_tokens"] = r.promptTokens; u["completion_tokens"] = r.tokens; u["total_tokens"] = r.promptTokens + r.tokens;
    return u;
}
}  // namespace

void refuse(Stream& s, int code, const std::string& why) {
    Json e = Json::object(); e["message"] = why; e["type"] = code == 500 ? "server_error" : "invalid_request_error";
    Json j = Json::object(); j["error"] = e;
    send(s, code, j);
}

void answer(Stream& s, const std::string& method, const std::string& path, const std::string& body) {
    Engine& eng = Engine::get();
    const std::string model = eng.modelFor(false), name = sys::fileName(model);
    if (method == "GET" && path == "/v1/models") {
        Json list = Json::array();
        if (!model.empty()) { Json m = Json::object(); m["id"] = name; m["object"] = "model"; m["owned_by"] = "dopplers-llm-play"; list.push(m); }
        Json j = Json::object(); j["object"] = "list"; j["data"] = list;
        send(s, 200, j); return;
    }
    if (method != "POST" || path != "/v1/chat/completions") { refuse(s, 404, "there is /v1/models and /v1/chat/completions"); return; }
    bool ok = false;
    const Json q = Json::parse(body, &ok);
    if (!ok || q.t != Json::Obj) { refuse(s, 400, "the request is not valid JSON"); return; }
    Json messages; std::string err;
    if (!messagesOf(q.get("messages"), messages, err)) { refuse(s, 400, err); return; }
    if (model.empty()) { refuse(s, 500, "no model is installed"); return; }
    std::string effort = q.str("reasoning_effort");
    if (effort.empty()) effort = Settings::get().str("reasoning");
    if (effort.empty() || effort == "auto") effort = "medium";
    const int limit = std::max(0, q.integer("max_completion_tokens", q.integer("max_tokens", 0)));
    const Json tools = q.str("tool_choice") == "none" ? Json::array() : q.get("tools").t == Json::Arr ? q.get("tools") : Json::array();
    const bool streaming = q.boolean("stream", false);
    const std::string id = "chatcmpl-" + sys::randomHex(12);
    const long long created = (long long)sys::epoch();

    std::atomic<bool> cancel{false};
    auto chunk = [&](const Json& delta, const std::string& finish, const Json* usage) {
        Json c = Json::object(); c["index"] = 0; c["delta"] = delta;
        if (finish.empty()) c["finish_reason"] = Json(); else c["finish_reason"] = finish;
        Json j = Json::object(); j["id"] = id; j["object"] = "chat.completion.chunk"; j["created"] = created; j["model"] = name;
        Json choices = Json::array(); choices.push(c); j["choices"] = choices;
        if (usage) j["usage"] = *usage;
        if (!put(s, "data: " + j.dump() + "\n\n")) cancel = true;            // the program went away
    };
    if (streaming) {
        put(s, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n");
        Json d = Json::object(); d["role"] = "assistant"; d["content"] = "";
        chunk(d, "", nullptr);
    }
    std::string text, thought, textLeft, thoughtLeft;
    auto piece = [&](const char* key, std::string& left, const std::string& more) {
        left += more;
        const size_t n = whole(left);
        if (!n) return;
        Json d = Json::object(); d[key] = sys::toUtf8(left.substr(0, n));
        left.erase(0, n);
        chunk(d, "", nullptr);
    };
    Engine::setTurn(0, Chats::get().anyBusy(), nullptr);
    const Reply r = eng.chat(model, true, messages, tools, effort, limit, cancel, [&](const Delta& d) {
        text += d.text; thought += d.reasoning;
        if (!streaming) return;
        if (!d.reasoning.empty()) piece("reasoning_content", thoughtLeft, d.reasoning);
        if (!d.text.empty()) piece("content", textLeft, d.text);
    });
    if (!r.ok) {
        const std::string why = r.error.empty() ? "the answer was stopped" : r.error;
        if (!streaming) { refuse(s, 500, why); return; }
        Json e = Json::object(); e["message"] = why;
        Json j = Json::object(); j["error"] = e;
        put(s, "data: " + j.dump() + "\n\ndata: [DONE]\n\n");
        return;
    }
    const std::string finish = !r.calls.empty() ? "tool_calls" : r.finish == "length" ? "length" : "stop";
    if (streaming) {
        if (!r.calls.empty()) { Json d = Json::object(); d["tool_calls"] = callsOf(r, true); chunk(d, "", nullptr); }
        const Json usage = usageOf(r);
        chunk(Json::object(), finish, &usage);
        put(s, "data: [DONE]\n\n");
        return;
    }
    Json m = Json::object(); m["role"] = "assistant"; m["content"] = sys::toUtf8(text);
    if (!thought.empty()) m["reasoning_content"] = sys::toUtf8(thought);
    if (!r.calls.empty()) m["tool_calls"] = callsOf(r, false);
    Json c = Json::object(); c["index"] = 0; c["message"] = m; c["finish_reason"] = finish;
    Json choices = Json::array(); choices.push(c);
    Json j = Json::object(); j["id"] = id; j["object"] = "chat.completion"; j["created"] = created; j["model"] = name;
    j["choices"] = choices; j["usage"] = usageOf(r);
    send(s, 200, j);
}
}  // namespace openai
