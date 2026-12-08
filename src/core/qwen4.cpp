#include "core/qwen4.h"
#include "util/sys.h"
#include <windows.h>
#include <algorithm>
#include <climits>

namespace qwen4 {
namespace {

// ---------------- Unicode helpers
unsigned next(const std::string& s, size_t& i) {           // one code point; a broken byte counts as itself
    const unsigned char c = (unsigned char)s[i];
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (i + n >= s.size()) n = 0;
    unsigned cp = n == 3 ? c & 7 : n == 2 ? c & 15 : n == 1 ? c & 31 : c;
    for (int k = 1; k <= n; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 63);
    i += n + 1;
    return cp;
}
enum class Kind { Letter, Number, Newline, Space, Other };
Kind kind(unsigned cp) {
    if (cp == '\r' || cp == '\n') return Kind::Newline;
    if (cp == ' ' || cp == '\t' || cp == 0x0B || cp == 0x0C || cp == 0x85 || cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) ||
        cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000) return Kind::Space;
    if (cp < 128) return isalpha((int)cp) ? Kind::Letter : isdigit((int)cp) ? Kind::Number : Kind::Other;
    if (cp >= 0x10000) return (cp >= 0x1D400 && cp <= 0x1D7FF) || (cp >= 0x20000 && cp <= 0x3FFFF) ? Kind::Letter : Kind::Other;
    const wchar_t w = (wchar_t)cp;
    WORD type = 0, c3 = 0;
    GetStringTypeW(CT_CTYPE1, &w, 1, &type);
    GetStringTypeW(CT_CTYPE3, &w, 1, &c3);
    if (type & C1_DIGIT) return Kind::Number;
    if ((type & C1_ALPHA) || (c3 & C3_NONSPACING)) return Kind::Letter;      // letters and combining marks: [p{L}p{M}]
    return Kind::Other;
}
std::string nfc(const std::string& s) {
    bool ascii = true;
    for (unsigned char c : s) ascii &= c < 128;
    if (ascii) return s;
    const std::wstring w = sys::widen(s);
    const int n = NormalizeString(NormalizationC, w.data(), (int)w.size(), nullptr, 0);
    if (n <= 0) return s;
    std::wstring o((size_t)n, 0);
    const int m = NormalizeString(NormalizationC, w.data(), (int)w.size(), &o[0], n);
    if (m <= 0) return s;
    o.resize((size_t)m);
    return sys::narrow(o);
}
void utf8(std::string& o, unsigned cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 63)); }
    else { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63)); }
}

// ---------------- the pre-tokenizer of Qwen:
// '(?i:[sdmt]|ll|ve|re)|[^\r\n\p{L}\p{N}]?\p{L}+|\p{N}| ?[^\s\p{L}\p{N}]+[\r\n]*|\s*[\r\n]+|\s+(?!\S)|\s+
std::vector<std::string> split(const std::string& s) {
    struct C { Kind k; size_t at; unsigned cp; };
    std::vector<C> c;
    for (size_t i = 0; i < s.size();) { const size_t at = i; const unsigned cp = next(s, i); c.push_back({kind(cp), at, cp}); }
    c.push_back({Kind::Space, s.size(), 0});                // end marker, never matched: see n
    const size_t n = c.size() - 1;
    std::vector<std::string> out;
    auto take = [&](size_t from, size_t to) { out.push_back(s.substr(c[from].at, c[to].at - c[from].at)); };
    auto white = [&](size_t i) { return i < n && (c[i].k == Kind::Space || c[i].k == Kind::Newline); };
    auto other = [&](size_t i) { return i < n && c[i].k == Kind::Other; };
    for (size_t i = 0; i < n;) {
        size_t e = i;
        if (c[i].cp == '\'' && i + 1 < n) {                 // contractions
            const unsigned a = c[i + 1].cp | 32, b = i + 2 < n ? c[i + 2].cp | 32 : 0;
            if (a == 's' || a == 'd' || a == 'm' || a == 't') e = i + 2;
            else if ((a == 'l' && b == 'l') || (a == 'v' && b == 'e') || (a == 'r' && b == 'e')) e = i + 3;
        }
        if (e == i) {                                       // one optional sign or blank, then letters
            size_t p = i;
            if (c[p].k != Kind::Newline && c[p].k != Kind::Letter && c[p].k != Kind::Number && p + 1 < n && c[p + 1].k == Kind::Letter) p++;
            if (c[p].k == Kind::Letter) { while (p < n && c[p].k == Kind::Letter) p++; e = p; }
        }
        if (e == i && c[i].k == Kind::Number) e = i + 1;
        if (e == i) {                                       // signs, with the newlines after them
            const size_t p = c[i].cp == ' ' && other(i + 1) ? i + 1 : i;
            if (other(p)) { size_t q = p; while (other(q)) q++; while (q < n && c[q].k == Kind::Newline) q++; e = q; }
        }
        if (e == i && white(i)) {
            size_t q = i;
            while (white(q)) q++;
            size_t lastNewline = 0;
            for (size_t k = i; k < q; k++) if (c[k].k == Kind::Newline) lastNewline = k + 1;
            if (lastNewline) e = lastNewline;                // up to the last newline of the run
            else if (q == n || q - i == 1) e = q;
            else e = q - 1;                                  // the last blank goes with what follows
        }
        if (e == i) e = i + 1;
        take(i, e);
        i = e;
    }
    return out;
}

// ---------------- the o200k pre-tokenizer (Inkling): words are split where the letter case changes
// [^\r\n\p{L}\p{N}]?U*L+(contraction)?|[^\r\n\p{L}\p{N}]?U+L*(contraction)?|\p{N}{1,3}| ?[^\s\p{L}\p{N}]+[\r\n/]*|
// \s*[\r\n]+|\s+(?!\S)|\s+   where U is [Lu Lt Lm Lo M] and L is [Ll Lm Lo M]
std::vector<std::string> splitCased(const std::string& s) {
    struct C { Kind k; size_t at; unsigned cp; bool upper, lower; };      // a letter with neither case counts as both
    std::vector<C> c;
    for (size_t i = 0; i < s.size();) {
        const size_t at = i;
        const unsigned cp = next(s, i);
        C x = {kind(cp), at, cp, false, false};
        if (x.k == Kind::Letter) {
            if (cp < 128) { x.upper = isupper((int)cp) != 0; x.lower = !x.upper; }
            else {
                WORD type = 0;
                if (cp < 0x10000) { const wchar_t w = (wchar_t)cp; GetStringTypeW(CT_CTYPE1, &w, 1, &type); }
                x.upper = !(type & C1_LOWER) || (type & C1_UPPER);
                x.lower = !(type & C1_UPPER) || (type & C1_LOWER);
            }
        }
        c.push_back(x);
    }
    c.push_back({Kind::Space, s.size(), 0, false, false});
    const size_t n = c.size() - 1;
    std::vector<std::string> out;
    auto white = [&](size_t i) { return i < n && (c[i].k == Kind::Space || c[i].k == Kind::Newline); };
    auto other = [&](size_t i) { return i < n && c[i].k == Kind::Other; };
    auto letter = [&](size_t i) { return i < n && c[i].k == Kind::Letter; };
    for (size_t i = 0; i < n;) {
        size_t e = i;
        size_t p = i;
        if (c[p].k != Kind::Newline && c[p].k != Kind::Letter && c[p].k != Kind::Number && letter(p + 1)) p++;
        if (letter(p)) {
            size_t run = p, both = 0;                        // run: U*; both: just after its last uncased letter
            while (letter(run) && c[run].upper) { if (c[run].lower) both = run + 1; run++; }
            if (letter(run) && c[run].lower) { while (letter(run) && c[run].lower) run++; e = run; }
            else e = both ? both : run;
            if (e + 1 < n && c[e].cp == '\'') {              // contractions
                const unsigned a = c[e + 1].cp | 32, b = e + 2 < n ? c[e + 2].cp | 32 : 0;
                if (a == 's' || a == 't' || a == 'm' || a == 'd') e += 2;
                else if ((a == 'r' && b == 'e') || (a == 'v' && b == 'e') || (a == 'l' && b == 'l')) e += 3;
            }
        }
        if (e == i && c[i].k == Kind::Number) { e = i; while (e < n && e < i + 3 && c[e].k == Kind::Number) e++; }
        if (e == i) {
            const size_t q0 = c[i].cp == ' ' && other(i + 1) ? i + 1 : i;
            if (other(q0)) { size_t q = q0; while (other(q)) q++; while (q < n && (c[q].k == Kind::Newline || c[q].cp == '/')) q++; e = q; }
        }
        if (e == i && white(i)) {
            size_t q = i;
            while (white(q)) q++;
            size_t lastNewline = 0;
            for (size_t k = i; k < q; k++) if (c[k].k == Kind::Newline) lastNewline = k + 1;
            if (lastNewline) e = lastNewline;
            else if (q == n || q - i == 1) e = q;
            else e = q - 1;
        }
        if (e == i) e = i + 1;
        out.push_back(s.substr(c[i].at, c[e].at - c[i].at));
        i = e;
    }
    return out;
}

// ---------------- JSON the way the template's tojson writes it: ", " and ": " between things
void spaced(std::string& o, const Json& j) {
    if (j.t == Json::Arr) {
        o += '[';
        for (size_t i = 0; i < j.a.size(); i++) { if (i) o += ", "; spaced(o, j.a[i]); }
        o += ']';
    } else if (j.t == Json::Obj) {
        o += '{';
        for (size_t i = 0; i < j.o.size(); i++) { if (i) o += ", "; Json::esc(o, j.o[i].first); o += ": "; spaced(o, j.o[i].second); }
        o += '}';
    } else o += j.dump();
}
std::string trim(const std::string& s) { return sys::trim(s); }
}  // namespace

// ================================================================ tokenizer
bool Tokenizer::load(const std::string& file, std::string& err) {
    std::string text;
    bool ok = false;
    if (!sys::readFile(file, text)) { err = "the tokenizer file is missing: " + file; return false; }
    const Json j = Json::parse(text, &ok);
    const Json& model = j.get("model");
    if (!ok || model.get("vocab").t != Json::Obj) { err = "the tokenizer file cannot be read: " + file; return false; }
    // how this model cuts text into words, and whether it normalises it first: as the file says
    cased_ = j.get("pre_tokenizer").dump().find("p{Lu}") != std::string::npos;
    normalised_ = !j.get("normalizer").isNull();
    vocab_.clear(); specials_.clear(); ranks_.clear(); cache_.clear();
    // the printable stand-ins byte-level BPE uses for the 256 bytes
    {
        int extra = 0;
        for (int b = 0; b < 256; b++) {
            const bool plain = (b >= 33 && b <= 126) || (b >= 161 && b <= 172) || (b >= 174 && b <= 255);
            byteChar_[b].clear();
            utf8(byteChar_[b], plain ? (unsigned)b : 256u + (unsigned)extra++);
        }
    }
    std::unordered_map<std::string, int> back;
    for (int b = 0; b < 256; b++) back[byteChar_[b]] = b;
    int top = 0;
    for (auto& kv : model.get("vocab").o) top = std::max(top, kv.second.integer(0));
    for (auto& a : j.get("added_tokens").a) top = std::max(top, a.integer("id", 0));
    bytes_.assign((size_t)top + 1, std::string());
    vocab_.reserve(model.get("vocab").o.size() * 2);
    for (auto& kv : model.get("vocab").o) {
        const int id = kv.second.integer(0);
        vocab_[kv.first] = id;
        std::string raw;
        for (size_t i = 0; i < kv.first.size();) {
            const size_t at = i;
            next(kv.first, i);
            auto it = back.find(kv.first.substr(at, i - at));
            if (it != back.end()) raw += (char)it->second;
        }
        bytes_[(size_t)id] = raw;
    }
    for (auto& a : j.get("added_tokens").a) {
        const int id = a.integer("id", 0);
        specials_[a.str("content")] = id;
        bytes_[(size_t)id] = a.str("content");
    }
    const auto& merges = model.get("merges").a;
    ranks_.reserve(merges.size() * 2);
    for (size_t r = 0; r < merges.size(); r++) {
        const Json& m = merges[r];
        ranks_[m.t == Json::Arr && m.a.size() == 2 ? m.a[0].asStr() + " " + m.a[1].asStr() : m.asStr()] = (int)r;
    }
    return !vocab_.empty() && !ranks_.empty();
}

int Tokenizer::special(const std::string& token) const {
    auto it = specials_.find(token);
    return it == specials_.end() ? -1 : it->second;
}
const std::string& Tokenizer::bytes(int id) const {
    static const std::string none;
    return id >= 0 && (size_t)id < bytes_.size() ? bytes_[(size_t)id] : none;
}

void Tokenizer::word(const std::string& piece, std::vector<int>& out) const {
    auto hit = cache_.find(piece);
    if (hit != cache_.end()) { out.insert(out.end(), hit->second.begin(), hit->second.end()); return; }
    std::vector<std::string> parts;
    for (unsigned char b : piece) parts.push_back(byteChar_[b]);
    while (parts.size() > 1) {
        int best = INT_MAX;
        for (size_t i = 0; i + 1 < parts.size(); i++) {
            auto r = ranks_.find(parts[i] + " " + parts[i + 1]);
            if (r != ranks_.end() && r->second < best) best = r->second;
        }
        if (best == INT_MAX) break;
        std::vector<std::string> merged;
        for (size_t i = 0; i < parts.size();) {
            if (i + 1 < parts.size()) {
                auto r = ranks_.find(parts[i] + " " + parts[i + 1]);
                if (r != ranks_.end() && r->second == best) { merged.push_back(parts[i] + parts[i + 1]); i += 2; continue; }
            }
            merged.push_back(parts[i++]);
        }
        parts.swap(merged);
    }
    std::vector<int> ids;
    for (auto& p : parts) {
        auto v = vocab_.find(p);
        if (v != vocab_.end()) ids.push_back(v->second);
    }
    out.insert(out.end(), ids.begin(), ids.end());
    if (piece.size() <= 24 && cache_.size() < 100000) cache_[piece] = std::move(ids);
}

void Tokenizer::encode(const std::string& text, std::vector<int>& out) const {
    const std::string plain = normalised_ ? nfc(text) : text;
    for (auto& piece : cased_ ? splitCased(plain) : split(plain)) word(piece, out);
}

// ================================================================ prompt
std::string effortFor(const std::string& word) {
    if (word == "none" || word == "off" || word == "minimal") return "off";
    if (word == "low") return "low";
    if (word == "xhigh" || word == "max") return "xhigh";
    return "high";
}

bool prompt(const Tokenizer& tok, const Json& messages, const Json& tools, const std::string& effort, Prompt& out, std::string& err) {
    const int imStart = tok.special("<|im_start|>"), imEnd = tok.special("<|im_end|>"), thinkId = tok.special("<think>"),
              thinkEnd = tok.special("</think>"), callStart = tok.special("<tool_call>"), callEnd = tok.special("</tool_call>"),
              visStart = tok.special("<|vision_start|>"), visPad = tok.special("<|image_pad|>"), visEnd = tok.special("<|vision_end|>");
    if (imStart < 0 || imEnd < 0 || thinkId < 0 || thinkEnd < 0) { err = "this tokenizer is not Qwen4's"; return false; }
    std::vector<int>& ids = out.ids;
    auto text = [&](const std::string& s) { tok.encode(s, ids); };
    auto open = [&](const std::string& role) { ids.push_back(imStart); text(role + "\n"); };
    auto close = [&] { ids.push_back(imEnd); text("\n"); };
    auto tag = [&](int id, const char* spelled) { if (id >= 0) ids.push_back(id); else text(spelled); };
    // content: a string, or parts with text and pictures
    auto content = [&](const Json& c, bool trimmed) {
        if (c.t == Json::Str) { text(trimmed ? trim(c.s) : c.s); return; }
        for (auto& part : c.a) {
            if (part.str("type") == "text") text(trimmed ? trim(part.str("text")) : part.str("text"));
            else if (part.str("type") == "image_url") {
                ids.push_back(visStart); ids.push_back(visPad); ids.push_back(visEnd);
                out.images.push_back(part.get("image_url").str("url"));
            }
        }
    };

    open("system");
    text("Reasoning effort is set to " + effort + ".");
    if (!tools.a.empty()) {
        text("\n\n# Tools\n\nYou may call one or more functions to assist with the user query.\n\nYou are provided with function signatures within <tools></tools> XML tags:\n<tools>\n");
        for (auto& t : tools.a) { std::string line; spaced(line, t); text(line + "\n"); }
        text("</tools>\n\nIf you choose to call a function, use exactly this format:\n");
        tag(callStart, "<tool_call>");
        text("\n<function={function-name}>\n<parameter={parameter-name}>\n{parameter-value}\n</parameter>\n</function>\n");
        tag(callEnd, "</tool_call>");
    }
    close();

    for (auto& m : messages.a) {
        const std::string role = m.str("role");
        if (role == "system" || role == "user") {
            open(role);
            content(m.get("content"), false);
            close();
        } else if (role == "tool") {
            open("tool");
            content(m.get("content"), false);
            text("\n");
            close();
        } else if (role == "assistant") {
            open("assistant");
            ids.push_back(thinkId);
            const std::string reasoning = trim(m.str("reasoning_content"));
            if (!reasoning.empty()) text(reasoning);
            ids.push_back(thinkEnd);
            content(m.get("content"), true);
            for (auto& call : m.get("tool_calls").a) {
                const Json& f = call.get("function");
                tag(callStart, "<tool_call>");
                text("\n<function=" + f.str("name") + ">\n");
                bool ok = false;
                const Json args = f.get("arguments").t == Json::Str ? Json::parse(f.str("arguments"), &ok) : f.get("arguments");
                for (auto& a : args.o) {
                    std::string v;
                    if (a.second.t == Json::Str) v = a.second.s; else spaced(v, a.second);
                    text("<parameter=" + a.first + ">\n" + v + "\n</parameter>\n");
                }
                text("</function>\n");
                tag(callEnd, "</tool_call>");
            }
            close();
        }
    }
    open("assistant");
    ids.push_back(thinkId);
    if (effort == "off") ids.push_back(thinkEnd);
    return true;
}

// ================================================================ answer
bool parseCall(const std::string& body, const Json& tools, Call& out) {
    const size_t f = body.find("<function=");
    if (f == std::string::npos) return false;
    const size_t fe = body.find('>', f);
    if (fe == std::string::npos) return false;
    out.name = trim(body.substr(f + 10, fe - f - 10));
    // the declared type of each parameter: the model writes everything as text
    Json types;
    for (auto& t : tools.a)
        if (t.get("function").str("name") == out.name) types = t.get("function").get("parameters").get("properties");
    Json args = Json::object();
    for (size_t p = body.find("<parameter=", fe); p != std::string::npos; p = body.find("<parameter=", p + 1)) {
        const size_t ne = body.find('>', p);
        if (ne == std::string::npos) break;
        const std::string name = trim(body.substr(p + 11, ne - p - 11));
        size_t v = ne + 1;
        if (body.compare(v, 1, "\n") == 0) v++;
        // the value ends at the closing tag that is followed by the next parameter or the end of the function
        size_t e = body.find("</parameter>", v);
        while (e != std::string::npos) {
            size_t after = e + 12;
            while (after < body.size() && isspace((unsigned char)body[after])) after++;
            if (after >= body.size() || body.compare(after, 11, "<parameter=") == 0 || body.compare(after, 11, "</function>") == 0) break;
            e = body.find("</parameter>", e + 1);
        }
        std::string value = body.substr(v, e == std::string::npos ? std::string::npos : e - v);
        if (!value.empty() && value.back() == '\n') value.pop_back();
        const std::string type = types.get(name).str("type");
        bool ok = false;
        if (type == "integer" || type == "number") {
            char* end = nullptr;
            const double d = strtod(value.c_str(), &end);
            args[name] = end && end != value.c_str() ? Json(d) : Json(value);
        } else if (type == "boolean") args[name] = Json(sys::lower(trim(value)) == "true" || trim(value) == "1");
        else if (type == "object" || type == "array") { const Json j = Json::parse(value, &ok); args[name] = ok ? j : Json(value); }
        else args[name] = Json(value);
        if (e == std::string::npos) break;
        p = e;
    }
    out.arguments = args.dump();
    return !out.name.empty();
}

Reader::Reader(const Tokenizer& tok, const Json& tools, bool thinking) : tok_(tok), tools_(tools), in_(thinking ? In::Thought : In::Text) {
    think_ = tok.special("<think>"); thinkEnd_ = tok.special("</think>");
    callStart_ = tok.special("<tool_call>"); callEnd_ = tok.special("</tool_call>");
    end_ = tok.special("<|im_end|>"); endText_ = tok.special("<|endoftext|>");
}

// the part of the pending bytes that ends on a whole UTF-8 character
std::string Reader::whole(std::string& pending, bool all) {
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

void Reader::add(int id, std::string& text, std::string& reasoning, bool& toolStarted) {
    auto flush = [&](bool all) {
        const std::string s = whole(pending_, all);
        if (in_ == In::Thought) reasoning += s; else if (in_ == In::Text) text += s; else call_ += s;
    };
    if (id == end_ || id == endText_ || id == think_) { flush(true); return; }
    if (id == thinkEnd_ && in_ == In::Thought) { flush(true); in_ = In::Text; return; }
    if (id == callStart_) { flush(true); in_ = In::Call; call_.clear(); toolStarted = true; return; }
    if (id == callEnd_ && in_ == In::Call) {
        flush(true);
        Call c;
        if (parseCall(call_, tools_, c)) calls.push_back(c); else text += "<tool_call>" + call_ + "</tool_call>";
        call_.clear();
        in_ = In::Text;
        return;
    }
    pending_ += tok_.bytes(id);
    flush(false);
}

void Reader::finish(std::string& text, std::string& reasoning) {
    const std::string s = whole(pending_, true);
    if (in_ == In::Thought) reasoning += s;
    else if (in_ == In::Text) text += s;
    else {                                                   // cut off inside a call
        call_ += s;
        Call c;
        if (call_.find("</function>") != std::string::npos && parseCall(call_, tools_, c)) calls.push_back(c);
    }
}

}  // namespace qwen4
