#include "core/pdf.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>

namespace pdf {
namespace {

const size_t kMostStream = 64u * 1024 * 1024, kMostText = 8u * 1024 * 1024;

// ------------------------------------------------------------ unpacking (RFC 1950 and 1951)
struct Bits {
    const unsigned char* p; size_t n, at = 0;
    uint32_t hold = 0; int have = 0; bool over = false;
    int get(int count) {
        while (have < count) {
            if (at >= n) { over = true; return 0; }
            hold |= (uint32_t)p[at++] << have; have += 8;
        }
        const int v = (int)(hold & ((1u << count) - 1));
        hold >>= count; have -= count;
        return v;
    }
};
struct Huffman {
    short count[16] = {0}, symbol[320] = {0};
    void build(const unsigned char* lengths, int n) {
        memset(count, 0, sizeof count);
        for (int i = 0; i < n; i++) count[lengths[i]]++;
        count[0] = 0;
        short offset[16]; offset[1] = 0;
        for (int i = 1; i < 15; i++) offset[i + 1] = (short)(offset[i] + count[i]);
        for (int i = 0; i < n; i++) if (lengths[i]) symbol[offset[lengths[i]]++] = (short)i;
    }
    int next(Bits& b) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; len++) {
            code |= b.get(1);
            const int c = count[len];
            if (code - first < c) return symbol[index + code - first];
            index += c; first = (first + c) << 1; code <<= 1;
            if (b.over) break;
        }
        return -1;
    }
};

// what could be unpacked is kept when the data is cut off or damaged
std::string inflate(const std::string& in) {
    std::string out;
    if (in.size() < 2) return out;
    Bits b{(const unsigned char*)in.data(), in.size()};
    if ((b.p[0] & 0x0F) == 8 && ((b.p[0] << 8) + b.p[1]) % 31 == 0) b.at = 2;      // zlib header
    static const short lengthBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const short lengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const unsigned short distBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const short distExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        const int last = b.get(1), type = b.get(2);
        if (b.over || type == 3) break;
        if (type == 0) {
            b.hold = 0; b.have = 0;
            if (b.at + 4 > b.n) break;
            size_t len = b.p[b.at] | (b.p[b.at + 1] << 8);
            b.at += 4;
            len = std::min(len, b.n - b.at);
            out.append((const char*)b.p + b.at, len);
            b.at += len;
        } else {
            Huffman lit, dist;
            unsigned char lengths[320] = {0};
            if (type == 1) {
                for (int i = 0; i < 288; i++) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
                lit.build(lengths, 288);
                memset(lengths, 5, 30);
                dist.build(lengths, 30);
            } else {
                const int nlit = b.get(5) + 257, ndist = b.get(5) + 1, ncode = b.get(4) + 4;
                static const unsigned char order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                unsigned char code[19] = {0};
                for (int i = 0; i < ncode; i++) code[order[i]] = (unsigned char)b.get(3);
                Huffman h;
                h.build(code, 19);
                int i = 0;
                while (i < nlit + ndist && !b.over) {
                    const int s = h.next(b);
                    if (s < 0) return out;
                    if (s < 16) { lengths[i++] = (unsigned char)s; continue; }
                    int repeat = s == 16 ? 3 + b.get(2) : s == 17 ? 3 + b.get(3) : 11 + b.get(7);
                    if (s == 16 && !i) return out;
                    const unsigned char v = s == 16 ? lengths[i - 1] : 0;
                    while (repeat-- && i < nlit + ndist) lengths[i++] = v;
                }
                lit.build(lengths, nlit);
                dist.build(lengths + nlit, ndist);
            }
            for (;;) {
                const int s = lit.next(b);
                if (s < 0 || b.over) return out;
                if (s < 256) out += (char)s;
                else if (s == 256) break;
                else {
                    if (s > 285) return out;
                    const int len = lengthBase[s - 257] + b.get(lengthExtra[s - 257]);
                    const int d = dist.next(b);
                    if (d < 0 || d > 29) return out;
                    const size_t back = distBase[d] + (size_t)b.get(distExtra[d]);
                    if (back > out.size()) return out;
                    for (int i = 0; i < len; i++) out += out[out.size() - back];
                }
                if (out.size() > kMostStream) return out;
            }
        }
        if (last || out.size() > kMostStream) break;
    }
    return out;
}

// ------------------------------------------------------------ values
struct Obj;
using ObjPtr = std::shared_ptr<Obj>;
struct Obj {
    enum Type { Null, Bool, Num, Name, String, Array, Dict, Ref, Word } t = Null;
    double n = 0;                                   // Num, Bool; Ref: the object's number
    std::string s;                                  // Name, String, Word
    std::vector<ObjPtr> a;
    std::map<std::string, ObjPtr> d;
    std::string stream;                             // still packed
    bool hasStream = false;
};

bool white(char c) { return c == 0 || c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }
bool delimiter(char c) { return white(c) || strchr("()<>[]{}/%", c); }
int hexOf(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

struct Parser {
    const std::string& s; size_t at;
    bool refs;                                      // "1 0 R" is one value (not so in a page's drawing instructions)
    int depth = 0;
    void space() {
        while (at < s.size()) {
            if (white(s[at])) at++;
            else if (s[at] == '%') while (at < s.size() && s[at] != '\n' && s[at] != '\r') at++;
            else break;
        }
    }
    std::string word() {
        const size_t a = at;
        while (at < s.size() && !delimiter(s[at])) at++;
        return s.substr(a, at - a);
    }
    ObjPtr value() {
        ObjPtr o = std::make_shared<Obj>();
        space();
        if (at >= s.size() || depth > 40) { at = s.size(); return o; }
        const char c = s[at];
        if (c == '/') {
            at++;
            const std::string w = word();
            o->t = Obj::Name;
            for (size_t i = 0; i < w.size(); i++)
                if (w[i] == '#' && i + 2 < w.size() && hexOf(w[i + 1]) >= 0 && hexOf(w[i + 2]) >= 0) { o->s += (char)(hexOf(w[i + 1]) * 16 + hexOf(w[i + 2])); i += 2; }
                else o->s += w[i];
        } else if (c == '(') {
            at++;
            o->t = Obj::String;
            int open = 1;
            while (at < s.size()) {
                char x = s[at++];
                if (x == '\\' && at < s.size()) {
                    x = s[at++];
                    if (x >= '0' && x <= '7') {
                        int v = x - '0';
                        for (int k = 0; k < 2 && at < s.size() && s[at] >= '0' && s[at] <= '7'; k++) v = v * 8 + s[at++] - '0';
                        o->s += (char)v;
                    } else if (x == 'n') o->s += '\n';
                    else if (x == 'r') o->s += '\r';
                    else if (x == 't') o->s += '\t';
                    else if (x == 'b') o->s += '\b';
                    else if (x == 'f') o->s += '\f';
                    else if (x == '\r') { if (at < s.size() && s[at] == '\n') at++; }
                    else if (x != '\n') o->s += x;
                    continue;
                }
                if (x == '(') open++;
                if (x == ')' && !--open) break;
                o->s += x;
            }
        } else if (c == '<' && at + 1 < s.size() && s[at + 1] == '<') {
            at += 2;
            o->t = Obj::Dict;
            depth++;
            for (;;) {
                space();
                if (at >= s.size()) break;
                if (s[at] == '>') { at += 2; break; }
                const ObjPtr k = value();
                if (k->t != Obj::Name) continue;
                o->d[k->s] = value();
            }
            depth--;
        } else if (c == '<') {
            at++;
            o->t = Obj::String;
            int half = -1;
            while (at < s.size() && s[at] != '>') {
                const int h = hexOf(s[at++]);
                if (h < 0) continue;
                if (half < 0) half = h; else { o->s += (char)(half * 16 + h); half = -1; }
            }
            if (half >= 0) o->s += (char)(half * 16);
            at++;
        } else if (c == '[') {
            at++;
            o->t = Obj::Array;
            depth++;
            for (;;) {
                space();
                if (at >= s.size()) break;
                if (s[at] == ']') { at++; break; }
                const size_t before = at;
                o->a.push_back(value());
                if (at == before) at++;
                if (o->a.size() > 200000) break;
            }
            depth--;
        } else if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
            const std::string w = word();
            o->t = Obj::Num; o->n = atof(w.c_str());
            if (refs && o->n >= 0 && w.find('.') == std::string::npos) {
                const size_t back = at;
                space();
                const std::string g = word();
                space();
                if (!g.empty() && g.find_first_not_of("0123456789") == std::string::npos && at < s.size() && s[at] == 'R' &&
                    (at + 1 >= s.size() || delimiter(s[at + 1]))) { at++; o->t = Obj::Ref; }
                else at = back;
            }
        } else if (c == ']' || c == '>' || c == ')' || c == '{' || c == '}') at++;
        else {
            const std::string w = word();
            if (w == "true" || w == "false") { o->t = Obj::Bool; o->n = w == "true"; }
            else if (w != "null") { o->t = Obj::Word; o->s = w; }
        }
        return o;
    }
};

// ------------------------------------------------------------ the file
struct Document {
    std::map<int, ObjPtr> objects;
    bool encrypted = false;
    ObjPtr none = std::make_shared<Obj>();

    ObjPtr resolve(ObjPtr o) const {
        for (int i = 0; o && o->t == Obj::Ref && i < 16; i++) {
            const auto it = objects.find((int)o->n);
            o = it == objects.end() ? none : it->second;
        }
        return o ? o : none;
    }
    ObjPtr get(const ObjPtr& o, const char* key) const {
        const ObjPtr r = resolve(o);
        const auto it = r->d.find(key);
        return it == r->d.end() ? none : resolve(it->second);
    }

    std::string unpack(const Obj& o) const {
        std::vector<ObjPtr> filters, params;
        const auto f = o.d.find("Filter"), p = o.d.find("DecodeParms");
        if (f != o.d.end()) { const ObjPtr v = resolve(f->second); if (v->t == Obj::Array) filters = v->a; else filters.push_back(v); }
        if (p != o.d.end()) { const ObjPtr v = resolve(p->second); if (v->t == Obj::Array) params = v->a; else params.push_back(v); }
        std::string data = o.stream;
        for (size_t i = 0; i < filters.size(); i++) {
            const std::string name = resolve(filters[i])->s;
            if (name == "FlateDecode" || name == "Fl") data = inflate(data);
            else if (name == "ASCIIHexDecode" || name == "AHx") {
                std::string out; int half = -1;
                for (char c : data) {
                    if (c == '>') break;
                    const int h = hexOf(c);
                    if (h < 0) continue;
                    if (half < 0) half = h; else { out += (char)(half * 16 + h); half = -1; }
                }
                data = out;
            } else if (name == "ASCII85Decode" || name == "A85") {
                std::string out; uint32_t v = 0; int n = 0;
                for (size_t k = data.compare(0, 2, "<~") == 0 ? 2 : 0; k < data.size(); k++) {
                    const char c = data[k];
                    if (c == '~') break;
                    if (c == 'z' && !n) { out.append(4, '\0'); continue; }
                    if (c < '!' || c > 'u') continue;
                    v = v * 85 + (uint32_t)(c - '!');
                    if (++n == 5) { for (int j = 3; j >= 0; j--) out += (char)(v >> (8 * j)); v = 0; n = 0; }
                }
                if (n > 1) {
                    for (int j = n; j < 5; j++) v = v * 85 + 84;
                    for (int j = 3; j > 4 - n; j--) out += (char)(v >> (8 * j));
                }
                data = out;
            } else return "";                        // a picture, or a way of packing that text does not use
            const ObjPtr parm = i < params.size() ? resolve(params[i]) : none;
            const int predictor = (int)get(parm, "Predictor")->n;
            if (predictor >= 10) {                   // PNG rows: each starts with how it was stored
                const int columns = std::max(1, (int)get(parm, "Columns")->n);
                const size_t row = (size_t)columns;
                std::string out, last(row, '\0');
                for (size_t k = 0; k + 1 + row <= data.size(); k += 1 + row) {
                    const int type = (unsigned char)data[k];
                    std::string line = data.substr(k + 1, row);
                    for (size_t x = 0; x < row; x++) {
                        const int left = x ? (unsigned char)line[x - 1] : 0, up = (unsigned char)last[x], upLeft = x ? (unsigned char)last[x - 1] : 0;
                        int add = type == 1 ? left : type == 2 ? up : type == 3 ? (left + up) / 2 : 0;
                        if (type == 4) {
                            const int q = left + up - upLeft, a = abs(q - left), c = abs(q - up), d = abs(q - upLeft);
                            add = a <= c && a <= d ? left : c <= d ? up : upLeft;
                        }
                        line[x] = (char)((unsigned char)line[x] + add);
                    }
                    out += line; last = line;
                }
                data = out;
            }
        }
        return data;
    }

    // every "12 0 obj" in the file, a later one replacing an earlier one (files are changed by adding to them);
    // this needs no table of contents, which is often wrong
    void read(const std::string& s) {
        std::vector<ObjPtr> packs;
        size_t at = 0;
        while ((at = s.find("obj", at)) != std::string::npos) {
            size_t p = at;
            at += 3;
            if (p == 0 || !white(s[p - 1])) continue;
            while (p > 0 && white(s[p - 1])) p--;
            const size_t genEnd = p;
            while (p > 0 && isdigit((unsigned char)s[p - 1])) p--;
            if (p == genEnd || p == 0 || !white(s[p - 1])) continue;
            while (p > 0 && white(s[p - 1])) p--;
            const size_t numEnd = p;
            while (p > 0 && isdigit((unsigned char)s[p - 1])) p--;
            if (p == numEnd) continue;
            const int number = atoi(s.substr(p, numEnd - p).c_str());
            Parser parser{s, at, true};
            ObjPtr o = parser.value();
            parser.space();
            if (s.compare(parser.at, 6, "stream") == 0) {
                size_t a = parser.at + 6;
                if (a < s.size() && s[a] == '\r') a++;
                if (a < s.size() && s[a] == '\n') a++;
                size_t end = std::string::npos;
                const auto len = o->d.find("Length");
                if (len != o->d.end() && len->second->t == Obj::Num && len->second->n >= 0 && a + (size_t)len->second->n <= s.size()) {
                    const size_t e = a + (size_t)len->second->n;
                    const size_t m = s.find("endstream", e);
                    if (m != std::string::npos && m - e <= 4) end = e;
                }
                if (end == std::string::npos) {
                    end = s.find("endstream", a);
                    if (end == std::string::npos) end = s.size();
                    while (end > a && (s[end - 1] == '\n' || s[end - 1] == '\r')) end--;
                }
                o->stream = s.substr(a, end - a);
                o->hasStream = true;
                parser.at = end;
                const auto type = o->d.find("Type");
                if (type != o->d.end() && type->second->s == "ObjStm") packs.push_back(o);
                if (type != o->d.end() && type->second->s == "XRef" && o->d.count("Encrypt")) encrypted = true;
            }
            objects[number] = o;
            at = std::max(at, parser.at);
        }
        for (size_t t = 0; (t = s.find("trailer", t)) != std::string::npos; t += 7) {
            Parser parser{s, t + 7, true};
            if (parser.value()->d.count("Encrypt")) encrypted = true;
        }
        if (encrypted) return;
        for (auto& pack : packs) {                    // objects kept together in one packed stream
            const std::string data = unpack(*pack);
            const int count = (int)get(pack, "N")->n, first = (int)get(pack, "First")->n;
            Parser head{data, 0, false};
            for (int i = 0; i < count && i < 100000; i++) {
                const int number = (int)head.value()->n, offset = (int)head.value()->n;
                if (first + offset < 0 || (size_t)(first + offset) >= data.size()) continue;
                Parser body{data, (size_t)(first + offset), true};
                if (!objects.count(number)) objects[number] = body.value();
            }
        }
    }
};

// ------------------------------------------------------------ fonts
void utf8(std::string& o, uint32_t c) {
    if (c == 0xFB00) { o += "ff"; return; }           // ligatures are searched as their letters
    if (c == 0xFB01) { o += "fi"; return; }
    if (c == 0xFB02) { o += "fl"; return; }
    if (c == 0xFB03) { o += "ffi"; return; }
    if (c == 0xFB04) { o += "ffl"; return; }
    if (c == 0xA0) c = ' ';
    if (c < 32 && c != '\t') return;
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 63)); o += (char)(0x80 | (c & 63)); }
    else { o += (char)(0xF0 | (c >> 18)); o += (char)(0x80 | ((c >> 12) & 63)); o += (char)(0x80 | ((c >> 6) & 63)); o += (char)(0x80 | (c & 63)); }
}
std::string utf16be(const std::string& s) {
    std::string o;
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        uint32_t c = (uint32_t)(unsigned char)s[i] << 8 | (unsigned char)s[i + 1];
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < s.size()) {
            const uint32_t low = (uint32_t)(unsigned char)s[i + 2] << 8 | (unsigned char)s[i + 3];
            c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
            i += 2;
        }
        utf8(o, c);
    }
    return o;
}
uint32_t codeOf(const std::string& s) { uint32_t v = 0; for (unsigned char c : s) v = v << 8 | c; return v; }

// what a shape is called, for fonts that only give names
uint32_t glyph(const std::string& n) {
    if (n.size() == 1) return (unsigned char)n[0];
    if (n.size() >= 5 && n.compare(0, 3, "uni") == 0) return (uint32_t)strtoul(n.substr(3, 4).c_str(), nullptr, 16);
    static const std::map<std::string, uint32_t> names = {
        {"space", ' '}, {"exclam", '!'}, {"quotedbl", '"'}, {"numbersign", '#'}, {"dollar", '$'}, {"percent", '%'}, {"ampersand", '&'},
        {"quotesingle", '\''}, {"parenleft", '('}, {"parenright", ')'}, {"asterisk", '*'}, {"plus", '+'}, {"comma", ','}, {"hyphen", '-'},
        {"period", '.'}, {"slash", '/'}, {"zero", '0'}, {"one", '1'}, {"two", '2'}, {"three", '3'}, {"four", '4'}, {"five", '5'}, {"six", '6'},
        {"seven", '7'}, {"eight", '8'}, {"nine", '9'}, {"colon", ':'}, {"semicolon", ';'}, {"less", '<'}, {"equal", '='}, {"greater", '>'},
        {"question", '?'}, {"at", '@'}, {"bracketleft", '['}, {"backslash", '\\'}, {"bracketright", ']'}, {"underscore", '_'},
        {"braceleft", '{'}, {"bar", '|'}, {"braceright", '}'}, {"quoteleft", 0x2018}, {"quoteright", 0x2019}, {"quotedblleft", 0x201C},
        {"quotedblright", 0x201D}, {"endash", 0x2013}, {"emdash", 0x2014}, {"bullet", 0x2022}, {"ellipsis", 0x2026}, {"Euro", 0x20AC},
        {"degree", 0xB0}, {"section", 0xA7}, {"copyright", 0xA9}, {"registered", 0xAE}, {"fi", 0xFB01}, {"fl", 0xFB02}, {"ff", 0xFB00},
        {"ffi", 0xFB03}, {"ffl", 0xFB04}, {"minus", '-'}, {"germandbls", 0xDF}, {"eacute", 0xE9}, {"egrave", 0xE8}, {"agrave", 0xE0},
        {"ccedilla", 0xE7}, {"udieresis", 0xFC}, {"odieresis", 0xF6}, {"adieresis", 0xE4}};
    const auto it = names.find(n);
    return it == names.end() ? 0 : it->second;
}
uint32_t winAnsi(unsigned c) {
    static const uint16_t high[32] = {0x20AC, 0, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0, 0x17D, 0,
                                      0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0, 0x17E, 0x178};
    return c >= 0x80 && c < 0xA0 ? high[c - 0x80] : c;
}

struct Font {
    int bytes = 1;                                  // how many bytes make one code
    std::map<uint32_t, std::string> unicode;        // from the file's own table
    std::map<uint32_t, uint32_t> named;             // from the names of the shapes
    std::map<uint32_t, double> widths;              // in thousandths of the size
    double usual = 500;
    bool composite = false;
};

// the file's table from codes to text ("ToUnicode")
void readMap(const std::string& data, Font& f) {
    Parser p{data, 0, false};
    std::vector<ObjPtr> held;
    while (p.at < data.size()) {
        const ObjPtr v = p.value();
        if (v->t != Obj::Word) { held.push_back(v); continue; }
        if (v->s == "endcodespacerange" && !held.empty()) f.bytes = std::max(1, std::min(4, (int)held[0]->s.size()));
        else if (v->s == "endbfchar") {
            for (size_t i = 0; i + 1 < held.size(); i += 2) f.unicode[codeOf(held[i]->s)] = utf16be(held[i + 1]->s);
        } else if (v->s == "endbfrange") {
            for (size_t i = 0; i + 2 < held.size(); i += 3) {
                const uint32_t from = codeOf(held[i]->s), to = codeOf(held[i + 1]->s);
                if (to < from || to - from > 65535 || f.unicode.size() > 200000) continue;
                const ObjPtr& dst = held[i + 2];
                for (uint32_t c = from; c <= to; c++) {
                    if (dst->t == Obj::Array) { if (c - from < dst->a.size()) f.unicode[c] = utf16be(dst->a[c - from]->s); continue; }
                    std::string s = dst->s;
                    if (s.size() >= 2) {
                        const uint32_t last = ((uint32_t)(unsigned char)s[s.size() - 2] << 8 | (unsigned char)s.back()) + (c - from);
                        s[s.size() - 2] = (char)(last >> 8); s[s.size() - 1] = (char)last;
                    }
                    f.unicode[c] = utf16be(s);
                }
            }
        }
        held.clear();
    }
}

Font fontOf(const Document& d, const ObjPtr& o) {
    Font f;
    f.composite = d.get(o, "Subtype")->s == "Type0";
    if (f.composite) {
        f.bytes = 2;
        const ObjPtr list = d.get(o, "DescendantFonts");
        const ObjPtr child = list->t == Obj::Array && !list->a.empty() ? d.resolve(list->a[0]) : d.none;
        const ObjPtr dw = d.get(child, "DW");
        f.usual = dw->t == Obj::Num ? dw->n : 1000;
        const ObjPtr w = d.get(child, "W");
        for (size_t i = 0; i + 1 < w->a.size() && f.widths.size() < 70000;) {
            const uint32_t from = (uint32_t)d.resolve(w->a[i])->n;
            const ObjPtr next = d.resolve(w->a[i + 1]);
            if (next->t == Obj::Array) { for (size_t k = 0; k < next->a.size(); k++) f.widths[from + (uint32_t)k] = d.resolve(next->a[k])->n; i += 2; }
            else if (i + 2 < w->a.size()) {
                const uint32_t to = (uint32_t)next->n;
                for (uint32_t c = from; c <= to && c - from < 65536; c++) f.widths[c] = d.resolve(w->a[i + 2])->n;
                i += 3;
            } else break;
        }
    } else {
        const int first = (int)d.get(o, "FirstChar")->n;
        const ObjPtr w = d.get(o, "Widths");
        for (size_t k = 0; k < w->a.size() && k < 512; k++) f.widths[(uint32_t)(first + (int)k)] = d.resolve(w->a[k])->n;
        const ObjPtr diff = d.get(d.get(o, "Encoding"), "Differences");
        uint32_t code = 0;
        for (auto& x : diff->a) {
            if (x->t == Obj::Num) code = (uint32_t)x->n;
            else if (x->t == Obj::Name) { const uint32_t c = glyph(x->s); if (c) f.named[code] = c; code++; }
        }
    }
    const ObjPtr map = d.get(o, "ToUnicode");
    if (map->hasStream) {
        const int bytes = f.bytes;
        readMap(d.unpack(*map), f);
        if (!f.composite) f.bytes = bytes;
    }
    return f;
}

// ------------------------------------------------------------ a page's drawing instructions
struct Matrix {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    Matrix times(const Matrix& m) const {          // this, then m
        return {a * m.a + b * m.c, a * m.b + b * m.d, c * m.a + d * m.c, c * m.b + d * m.d, e * m.a + f * m.c + m.e, e * m.b + f * m.d + m.f};
    }
};

struct Page {
    const Document& doc;
    std::string out;
    std::map<const Obj*, Font> fonts;
    double lastX = 0, lastY = 0, lastSize = 0;
    bool any = false;
    int forms = 0;

    struct State { Matrix ctm; const Font* font = nullptr; double size = 0, charSpace = 0, wordSpace = 0, scale = 1, leading = 0; };

    void show(const std::string& s, const State& st, Matrix& tm) {
        static const Font plain;
        const Font& f = st.font ? *st.font : plain;
        const int n = std::max(1, f.bytes);
        for (size_t i = 0; i + (size_t)n <= s.size() && out.size() < kMostText; i += (size_t)n) {
            const uint32_t code = codeOf(s.substr(i, (size_t)n));
            std::string t;
            const auto u = f.unicode.find(code);
            if (u != f.unicode.end()) t = u->second;
            else if (!f.composite) {
                const auto g = f.named.find(code);
                const uint32_t c = g != f.named.end() ? g->second : winAnsi(code);
                if (c) utf8(t, c);
            }
            const auto w = f.widths.find(code);
            const double width = (w != f.widths.end() ? w->second : f.usual) / 1000;
            const Matrix at = tm.times(st.ctm);
            const double size = std::max(0.01, std::fabs(st.size) * std::hypot(at.c, at.d));
            if (!t.empty()) {
                if (any) {
                    // another line, or a gap where a space would be
                    const double dx = at.e - lastX, dy = at.f - lastY, h = std::max(size, lastSize);
                    if (std::fabs(dy) > 0.5 * h || dx < -1.5 * h) { if (!out.empty() && out.back() != '\n') out += '\n'; }
                    else if (dx > 0.18 * h && !out.empty() && out.back() != ' ' && out.back() != '\n' && t != " ") out += ' ';
                }
                out += t;
                any = true;
            }
            const double advance = (width * st.size + st.charSpace + (n == 1 && code == 32 ? st.wordSpace : 0)) * st.scale;
            tm.e += advance * tm.a; tm.f += advance * tm.b;
            if (!t.empty()) {
                const Matrix after = tm.times(st.ctm);
                lastX = after.e; lastY = after.f; lastSize = size;
            }
        }
    }

    void run(const std::string& code, const ObjPtr& resources, State st, int depth) {
        Parser p{code, 0, false};
        std::vector<ObjPtr> args;
        std::vector<State> saved;
        Matrix tm, line;
        auto num = [&](size_t back) { return args.size() > back ? args[args.size() - 1 - back]->n : 0.0; };
        auto down = [&](double x, double y) { line = Matrix{1, 0, 0, 1, x, y}.times(line); tm = line; };
        while (p.at < code.size() && out.size() < kMostText) {
            const ObjPtr v = p.value();
            if (v->t != Obj::Word) { args.push_back(v); if (args.size() > 64) args.erase(args.begin()); continue; }
            const std::string& op = v->s;
            if (op == "q") saved.push_back(st);
            else if (op == "Q") { if (!saved.empty()) { st = saved.back(); saved.pop_back(); } }
            else if (op == "cm") st.ctm = Matrix{num(5), num(4), num(3), num(2), num(1), num(0)}.times(st.ctm);
            else if (op == "BT") { tm = Matrix(); line = Matrix(); }
            else if (op == "Tf" && args.size() >= 2) {
                const ObjPtr f = doc.get(doc.get(resources, "Font"), args[args.size() - 2]->s.c_str());
                auto it = fonts.find(f.get());
                if (it == fonts.end()) it = fonts.emplace(f.get(), fontOf(doc, f)).first;
                st.font = &it->second;
                st.size = num(0);
            } else if (op == "Tm") { line = Matrix{num(5), num(4), num(3), num(2), num(1), num(0)}; tm = line; }
            else if (op == "Td") down(num(1), num(0));
            else if (op == "TD") { st.leading = -num(0); down(num(1), num(0)); }
            else if (op == "T*") down(0, -st.leading);
            else if (op == "TL") st.leading = num(0);
            else if (op == "Tc") st.charSpace = num(0);
            else if (op == "Tw") st.wordSpace = num(0);
            else if (op == "Tz") st.scale = num(0) / 100;
            else if (op == "Tj" && !args.empty()) show(args.back()->s, st, tm);
            else if (op == "'" && !args.empty()) { down(0, -st.leading); show(args.back()->s, st, tm); }
            else if (op == "\"" && args.size() >= 3) { st.wordSpace = num(2); st.charSpace = num(1); down(0, -st.leading); show(args.back()->s, st, tm); }
            else if (op == "TJ" && !args.empty()) {
                for (auto& x : args.back()->a) {
                    if (x->t == Obj::String) show(x->s, st, tm);
                    else { const double move = -x->n / 1000 * st.size * st.scale; tm.e += move * tm.a; tm.f += move * tm.b; }
                }
            } else if (op == "Do" && !args.empty() && depth < 6 && forms < 2000) {
                const ObjPtr x = doc.get(doc.get(resources, "XObject"), args.back()->s.c_str());
                if (x->hasStream && doc.get(x, "Subtype")->s == "Form") {
                    forms++;
                    State inner = st;
                    const ObjPtr m = doc.get(x, "Matrix");
                    if (m->a.size() == 6) inner.ctm = Matrix{m->a[0]->n, m->a[1]->n, m->a[2]->n, m->a[3]->n, m->a[4]->n, m->a[5]->n}.times(st.ctm);
                    const ObjPtr own = doc.get(x, "Resources");
                    run(doc.unpack(*x), own->t == Obj::Dict ? own : resources, inner, depth + 1);
                }
            } else if (op == "BI") {                    // a picture written into the instructions: stepped over
                size_t e = p.at;
                while ((e = code.find("EI", e)) != std::string::npos && !(white(code[e - 1]) && (e + 2 >= code.size() || delimiter(code[e + 2])))) e += 2;
                p.at = e == std::string::npos ? code.size() : e + 2;
            }
            args.clear();
        }
    }
};

struct Leaf { ObjPtr page, resources; };
void pagesUnder(const Document& d, const ObjPtr& node, ObjPtr resources, std::vector<Leaf>& out, std::set<const Obj*>& seen, int depth) {
    if (depth > 40 || out.size() >= 5000 || !seen.insert(node.get()).second) return;
    const ObjPtr own = d.get(node, "Resources");
    if (own->t == Obj::Dict) resources = own;
    const ObjPtr kids = d.get(node, "Kids");
    if (kids->t == Obj::Array) for (auto& k : kids->a) pagesUnder(d, d.resolve(k), resources, out, seen, depth + 1);
    else if (d.get(node, "Type")->s == "Page") out.push_back({node, resources});
}
}  // namespace

bool text(const std::string& data, std::vector<std::string>& pages, std::string& err) {
    pages.clear();
    if (data.compare(0, 4, "%PDF") != 0 && data.substr(0, 1024).find("%PDF") == std::string::npos) { err = "this is not a PDF file"; return false; }
    Document d;
    d.read(data);
    if (d.encrypted) { err = "the PDF is protected with a password"; return false; }
    std::vector<Leaf> leaves;
    std::set<const Obj*> seen;
    for (auto& kv : d.objects)
        if (d.get(kv.second, "Type")->s == "Catalog") { leaves.clear(); seen.clear(); pagesUnder(d, d.get(kv.second, "Pages"), d.none, leaves, seen, 0); }
    if (leaves.empty())                              // a damaged list of pages: whatever pages there are
        for (auto& kv : d.objects) if (d.get(kv.second, "Type")->s == "Page") leaves.push_back({kv.second, d.get(kv.second, "Resources")});
    if (leaves.empty()) { err = "the PDF has no pages that can be read"; return false; }
    size_t total = 0;
    bool anything = false;
    for (auto& leaf : leaves) {
        const ObjPtr contents = d.get(leaf.page, "Contents");
        std::string code;
        if (contents->t == Obj::Array) for (auto& c : contents->a) { const ObjPtr part = d.resolve(c); if (part->hasStream) code += d.unpack(*part) + "\n"; }
        else if (contents->hasStream) code = d.unpack(*contents);
        Page page{d};
        page.run(code, leaf.resources, Page::State(), 0);
        total += page.out.size();
        anything |= page.out.find_first_not_of(" \n\t") != std::string::npos;
        pages.push_back(page.out);
        if (total > kMostText) break;
    }
    if (!anything) { err = "the PDF holds no text (scanned pages?)"; return false; }
    return true;
}
std::string unpack(const std::string& packed) { return inflate(packed); }

}  // namespace pdf
