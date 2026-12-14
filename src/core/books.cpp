#include "core/books.h"
#include "util/sys.h"
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace books {
namespace {

std::string fromPage(const std::string& s, unsigned page) {
    if (s.empty()) return "";
    const int n = MultiByteToWideChar(page, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)std::max(0, n), 0);
    if (n > 0) MultiByteToWideChar(page, 0, s.data(), (int)s.size(), &w[0], n);
    return sys::narrow(w);
}

uint16_t u16(const std::string& s, size_t at) { return at + 2 <= s.size() ? (uint16_t)((unsigned char)s[at] | (unsigned char)s[at + 1] << 8) : 0; }
uint32_t u32(const std::string& s, size_t at) { return at + 4 <= s.size() ? (uint32_t)u16(s, at) | (uint32_t)u16(s, at + 2) << 16 : 0; }

// ------------------------------------------------------------ the container of old Office files
struct Compound {
    const std::string& d;
    size_t sector = 512;
    std::vector<uint32_t> fat, mini;
    struct Entry { std::wstring name; int type = 0; uint32_t start = 0; uint64_t size = 0; };
    std::vector<Entry> entries;
    std::string small;                               // the stream short streams live in

    std::string chain(uint32_t start, uint64_t size) const {
        std::string out;
        for (uint32_t s = start; s < 0xFFFFFFFA && out.size() < size && out.size() <= d.size(); s = s < fat.size() ? fat[s] : 0xFFFFFFFE) {
            const size_t at = ((size_t)s + 1) * sector;
            if (at >= d.size()) break;
            out += d.substr(at, sector);
        }
        if (out.size() > size) out.resize((size_t)size);
        return out;
    }
    bool open() {
        if (d.size() < 512 || d.compare(0, 8, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8) != 0) return false;
        sector = (size_t)1 << std::min<uint16_t>(16, u16(d, 30));
        if (sector < 512) return false;
        const uint32_t fats = u32(d, 44), dirStart = u32(d, 48), miniStart = u32(d, 60);
        std::vector<uint32_t> where;
        for (int i = 0; i < 109; i++) where.push_back(u32(d, 76 + 4 * i));
        for (uint32_t s = u32(d, 68), n = 0; s < 0xFFFFFFFA && n < 4096 && where.size() < fats; n++) {
            const size_t at = ((size_t)s + 1) * sector;
            if (at + sector > d.size()) break;
            for (size_t i = 0; i + 4 < sector; i += 4) where.push_back(u32(d, at + i));
            s = u32(d, at + sector - 4);
        }
        for (size_t i = 0; i < where.size() && i < fats; i++) {
            const size_t at = ((size_t)where[i] + 1) * sector;
            if (where[i] >= 0xFFFFFFFA || at + sector > d.size()) continue;
            for (size_t k = 0; k < sector; k += 4) fat.push_back(u32(d, at + k));
        }
        const std::string dir = chain(dirStart, 16u << 20);
        for (size_t at = 0; at + 128 <= dir.size(); at += 128) {
            Entry e;
            const size_t len = std::min<size_t>(64, u16(dir, at + 64));
            for (size_t i = 0; i + 2 < len; i += 2) e.name += (wchar_t)u16(dir, at + i);
            e.type = (unsigned char)dir[at + 66];
            e.start = u32(dir, at + 116);
            e.size = u32(dir, at + 120);
            entries.push_back(e);
        }
        if (entries.empty()) return false;
        const std::string table = chain(miniStart, 16u << 20);
        for (size_t at = 0; at + 4 <= table.size(); at += 4) mini.push_back(u32(table, at));
        small = chain(entries[0].start, entries[0].size);
        return true;
    }
    std::string stream(const wchar_t* name) const {
        for (auto& e : entries) {
            if (e.type != 2 || e.name != name) continue;
            if (e.size >= 4096) return chain(e.start, e.size);
            std::string out;
            for (uint32_t s = e.start; s < 0xFFFFFFFA && out.size() < e.size; s = s < mini.size() ? mini[s] : 0xFFFFFFFE) {
                if ((size_t)s * 64 >= small.size()) break;
                out += small.substr((size_t)s * 64, 64);
            }
            if (out.size() > e.size) out.resize((size_t)e.size);
            return out;
        }
        return "";
    }
};

// Word's marks: ends of paragraphs and cells, and fields (the instructions are left out, what they show stays)
std::string tidy(const std::wstring& w) {
    std::wstring o;
    std::vector<bool> fields;                        // inside each open field: still in its instructions
    for (wchar_t c : w) {
        if (c == 0x13) { fields.push_back(true); continue; }
        if (c == 0x14) { if (!fields.empty()) fields.back() = false; continue; }
        if (c == 0x15) { if (!fields.empty()) fields.pop_back(); continue; }
        if (!fields.empty() && fields.back()) continue;
        if (c == 0x0D || c == 0x0B || c == 0x0C) o += L'\n';
        else if (c == 0x07) o += L'\t';
        else if (c == 0x1E) o += L'-';
        else if (c >= 32 || c == L'\t' || c == L'\n') o += c;
    }
    return sys::narrow(o);
}
}  // namespace

bool doc(const std::string& data, std::vector<docs::Part>& out, std::string& err) {
    Compound c{data};
    if (!c.open()) { err = "this is not a Word document"; return false; }
    const std::string word = c.stream(L"WordDocument");
    if (word.size() < 0x1AA || u16(word, 0) != 0xA5EC) { err = "this Word document is too old or of another kind"; return false; }
    const uint16_t flags = u16(word, 0x0A);
    if (flags & 0x0100) { err = "the document is protected with a password"; return false; }
    const std::string table = c.stream(flags & 0x0200 ? L"1Table" : L"0Table");
    size_t at = u32(word, 0x1A2);
    const size_t end = std::min(table.size(), at + (size_t)u32(word, 0x1A6));
    while (at + 3 <= end && table[at] == 1) at += 3 + u16(table, at + 1);       // formatting, not needed
    if (at + 5 > end || table[at] != 2) { err = "the text of the document cannot be found"; return false; }
    const size_t bytes = u32(table, at + 1), plc = at + 5;
    if (bytes < 4) { err = "the document is empty"; return false; }
    const size_t pieces = (bytes - 4) / 12;
    std::wstring all;
    for (size_t i = 0; i < pieces && all.size() < 8u << 20; i++) {
        const uint32_t from = u32(table, plc + 4 * i), to = u32(table, plc + 4 * (i + 1));
        if (to <= from || to - from > data.size()) continue;
        const uint32_t fc = u32(table, plc + 4 * (pieces + 1) + 8 * i + 2);
        const size_t length = to - from;
        if (fc & 0x40000000) {                       // one byte a letter
            const size_t start = (fc & 0x3FFFFFFF) / 2;
            if (start < word.size()) all += sys::widen(fromPage(word.substr(start, length), 1252));
        } else {
            for (size_t k = 0; k < length && (size_t)fc + 2 * k + 1 < word.size(); k++) all += (wchar_t)u16(word, fc + 2 * k);
        }
    }
    const std::string text = tidy(all);
    if (sys::trim(text).empty()) { err = "the document holds no text"; return false; }
    out.push_back({"", text});
    return true;
}

std::string rtf(const std::string& s) {
    std::wstring out;
    std::string bytes;                               // of the document's code page, not yet turned into letters
    unsigned page = 1252;
    struct Group { bool skip; int ucSkip; };
    std::vector<Group> stack;
    Group g{false, 1};
    int skipNext = 0;                                // the stand-in that follows a \u letter
    auto flush = [&] { if (!bytes.empty()) { out += sys::widen(fromPage(bytes, page)); bytes.clear(); } };
    auto put = [&](wchar_t c) { flush(); if (!g.skip) out += c; };
    for (size_t i = 0; i < s.size() && out.size() < 4u << 20;) {
        const char c = s[i];
        if (c == '{') { stack.push_back(g); i++; }
        else if (c == '}') { flush(); if (!stack.empty()) { g = stack.back(); stack.pop_back(); } i++; }
        else if (c == '\\' && i + 1 < s.size()) {
            const char n = s[i + 1];
            if (n == '\'' && i + 3 < s.size()) {
                if (skipNext) skipNext--;
                else if (!g.skip) bytes += (char)strtol(s.substr(i + 2, 2).c_str(), nullptr, 16);
                i += 4;
            } else if (n == '\\' || n == '{' || n == '}') { if (!g.skip) bytes += n; i += 2; }
            else if (n == '*') { g.skip = true; i += 2; }
            else if (n == '~') { put(L' '); i += 2; }
            else if (n == '\r' || n == '\n') { put(L'\n'); i += 2; }
            else if (isalpha((unsigned char)n)) {
                size_t a = i + 1, b = a;
                while (b < s.size() && isalpha((unsigned char)s[b])) b++;
                const std::string word = s.substr(a, b - a);
                size_t d = b;
                if (d < s.size() && s[d] == '-') d++;
                while (d < s.size() && isdigit((unsigned char)s[d])) d++;
                const long value = d > b ? strtol(s.c_str() + b, nullptr, 10) : 0;
                i = d < s.size() && s[d] == ' ' ? d + 1 : d;
                if (word == "par" || word == "line" || word == "sect" || word == "page" || word == "row") put(L'\n');
                else if (word == "tab" || word == "cell") put(L'\t');
                else if (word == "u") { flush(); if (!g.skip) out += (wchar_t)(value & 0xFFFF); skipNext = g.ucSkip; }
                else if (word == "uc") g.ucSkip = (int)value;
                else if (word == "ansicpg") { flush(); page = (unsigned)value; }
                else if (word == "emdash") put(0x2014);
                else if (word == "endash") put(0x2013);
                else if (word == "lquote") put(0x2018);
                else if (word == "rquote") put(0x2019);
                else if (word == "ldblquote") put(0x201C);
                else if (word == "rdblquote") put(0x201D);
                else if (word == "bullet") put(0x2022);
                else if (word == "fonttbl" || word == "colortbl" || word == "stylesheet" || word == "info" || word == "pict" || word == "header" ||
                         word == "footer" || word == "headerf" || word == "footerf" || word == "object" || word == "themedata" || word == "listtable" ||
                         word == "listoverridetable" || word == "xmlnstbl") g.skip = true;
                else if (word == "bin" && value > 0) i = std::min(s.size(), i + (size_t)value);
            } else i += 2;
        } else {
            if (c != '\r' && c != '\n') { if (skipNext) skipNext--; else if (!g.skip) bytes += c; }
            i++;
        }
    }
    flush();
    return sys::narrow(out);
}

namespace {
std::string entities(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '&') {
            const size_t e = s.find(';', i);
            if (e != std::string::npos && e - i < 10) {
                const std::string n = s.substr(i + 1, e - i - 1);
                if (n == "amp") o += '&';
                else if (n == "lt") o += '<';
                else if (n == "gt") o += '>';
                else if (n == "quot") o += '"';
                else if (n == "apos") o += '\'';
                else if (n.size() > 1 && n[0] == '#') {
                    const unsigned long c = n[1] == 'x' ? strtoul(n.c_str() + 2, nullptr, 16) : strtoul(n.c_str() + 1, nullptr, 10);
                    if (c && c < 0x10000) { const wchar_t w[2] = {(wchar_t)c, 0}; o += sys::narrow(w); }
                }
                i = e + 1;
                continue;
            }
        }
        o += s[i++];
    }
    return o;
}
}  // namespace

bool fb2(const std::string& data, std::vector<docs::Part>& out, std::string& title, std::string& err) {
    // the file says which letters it is written in; many older books use the Windows Cyrillic page
    std::string x = data;
    const std::string head = sys::lower(data.substr(0, 200));
    if (x.size() >= 2 && (unsigned char)x[0] == 0xFF && (unsigned char)x[1] == 0xFE)
        x = sys::narrow(std::wstring((const wchar_t*)(data.data() + 2), (data.size() - 2) / 2));
    else if (head.find("windows-1251") != std::string::npos) x = fromPage(data, 1251);
    else if (head.find("koi8-r") != std::string::npos) x = fromPage(data, 20866);
    else if (head.find("koi8-u") != std::string::npos) x = fromPage(data, 21866);
    else if (head.find("windows-1252") != std::string::npos || head.find("iso-8859-1") != std::string::npos) x = fromPage(data, 1252);
    if (x.find("<FictionBook") == std::string::npos && x.find(":FictionBook") == std::string::npos) { err = "this is not an FB2 book"; return false; }

    std::string book, author, name, line, part, place;
    std::vector<std::string> open;                   // the tags we are inside
    bool inTitle = false;
    int sections = 0;
    std::string heading;
    auto inside = [&](const char* tag) { return std::find(open.begin(), open.end(), tag) != open.end(); };
    auto endPart = [&] {
        if (!sys::trim(part).empty()) out.push_back({place, part});
        part.clear();
    };
    for (size_t i = 0; i < x.size();) {
        if (x[i] != '<') {
            size_t e = x.find('<', i);
            if (e == std::string::npos) e = x.size();
            if (!inside("binary")) {
                std::string t = entities(x.substr(i, e - i));
                for (char& c : t) if (c == '\r' || c == '\n' || c == '\t') c = ' ';
                if (inside("body")) line += t;
                else if (inside("title-info")) {
                    if (!open.empty() && open.back() == "book-title") book += t;
                    else if (inside("author") && !open.empty() && (open.back() == "first-name" || open.back() == "middle-name" || open.back() == "last-name" || open.back() == "nickname"))
                        name += (name.empty() ? "" : " ") + sys::trim(t);
                }
            }
            i = e;
            continue;
        }
        if (x.compare(i, 4, "<!--") == 0) { const size_t e = x.find("-->", i); i = e == std::string::npos ? x.size() : e + 3; continue; }
        const size_t e = x.find('>', i);
        if (e == std::string::npos) break;
        size_t a = i + 1;
        const bool closing = a < e && x[a] == '/';
        if (closing) a++;
        size_t b = a;
        while (b < e && x[b] != ' ' && x[b] != '/' && x[b] != '\r' && x[b] != '\n' && x[b] != '\t') b++;
        const std::string tag = x.substr(a, b - a);
        const bool empty = x[e - 1] == '/';
        i = e + 1;
        if (tag.empty() || tag[0] == '?' || tag[0] == '!') continue;
        if (!closing) {
            if (tag == "body") line.clear();
            if (tag == "section" && inside("body")) { if (++sections && std::count(open.begin(), open.end(), "section") == 0) { endPart(); place = "section " + std::to_string(out.size() + 1); } }
            if (tag == "title" && inside("body")) { inTitle = true; heading.clear(); }
            if (!empty) open.push_back(tag);
            else if (tag == "empty-line" && inside("body")) part += "\n";
            continue;
        }
        if (tag == "p" || tag == "v" || tag == "subtitle" || tag == "text-author") {
            const std::string t = sys::trim(line);
            line.clear();
            if (inTitle && !t.empty()) heading += (heading.empty() ? "" : " ") + t;
            else if (!t.empty()) part += t + "\n";
        } else if (tag == "title" && inTitle) {
            inTitle = false;
            if (!heading.empty()) {
                // the title of a chapter names the part and is not repeated in its text
                size_t cut = std::min<size_t>(heading.size(), 80);
                while (cut && cut < heading.size() && (heading[cut] & 0xC0) == 0x80) cut--;
                if (std::count(open.begin(), open.end(), "section") == 1 && part.empty()) { place = heading.substr(0, cut); if (cut < heading.size()) part = heading + "\n\n"; }
                else part += "\n" + heading + "\n\n";
            }
        } else if (tag == "stanza") part += "\n";
        else if (tag == "author" && inside("title-info")) { if (!name.empty()) author += (author.empty() ? "" : ", ") + name; name.clear(); }
        for (size_t k = open.size(); k-- > 0;) if (open[k] == tag) { open.resize(k); break; }
    }
    endPart();
    title = sys::trim(book);
    if (!author.empty()) title = author + (title.empty() ? "" : ". " + title);
    if (out.empty()) { err = "the book holds no text"; return false; }
    return true;
}
}  // namespace books
