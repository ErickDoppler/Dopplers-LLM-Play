#include "core/docs.h"
#include "core/pdf.h"
#include "core/books.h"
#include "util/sys.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <set>

namespace docs {
namespace {

std::string extOf(const std::string& p) {
    const std::string l = sys::lower(p);
    if (l.size() > 8 && l.compare(l.size() - 8, 8, ".fb2.zip") == 0) return "fbz";      // a packed book
    const size_t dot = p.find_last_of('.'), slash = p.find_last_of("\\/");
    return dot == std::string::npos || (slash != std::string::npos && dot < slash) ? "" : sys::lower(p.substr(dot + 1));
}
const std::set<std::string> kPlain = {"txt", "md", "markdown", "csv", "tsv", "log", "json", "xml", "yaml", "yml", "ini", "cfg", "conf", "toml",
    "c", "cpp", "cc", "h", "hpp", "cs", "java", "kt", "py", "js", "ts", "go", "rs", "php", "rb", "sh", "ps1", "bat", "cmd", "sql", "css", "tex", "srt"};
const std::set<std::string> kPacked = {"docx", "xlsx", "pptx", "odt", "pdf", "doc", "rtf", "fb2", "fbz"};

std::string systemTar() {
    wchar_t d[MAX_PATH]; GetSystemDirectoryW(d, MAX_PATH);
    return sys::narrow(d) + "\\tar.exe";
}

// UTF-16 and the system's own code page become UTF-8
std::string decode(const std::string& s) {
    if (s.size() >= 2 && (unsigned char)s[0] == 0xFF && (unsigned char)s[1] == 0xFE)
        return sys::narrow(std::wstring((const wchar_t*)(s.data() + 2), (s.size() - 2) / 2));
    if (sys::validUtf8(s)) return s.compare(0, 3, "\xEF\xBB\xBF") == 0 ? s.substr(3) : s;
    const int n = MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, 0);
    MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), &w[0], n);
    return sys::narrow(w);
}

std::string entity(const std::string& e) {
    if (e == "amp") return "&";
    if (e == "lt") return "<";
    if (e == "gt") return ">";
    if (e == "quot") return "\"";
    if (e == "apos") return "'";
    if (e == "nbsp") return " ";
    if (e.size() > 1 && e[0] == '#') {
        const unsigned long c = e[1] == 'x' ? strtoul(e.c_str() + 2, nullptr, 16) : strtoul(e.c_str() + 1, nullptr, 10);
        if (c && c < 0x10000) { const wchar_t w[2] = {(wchar_t)c, 0}; return sys::narrow(w); }
    }
    return "";
}

// the text between the tags; the tags in "breaks" end a line, those in "tabs" separate cells
std::string plainOf(const std::string& x, const std::set<std::string>& breaks, const std::set<std::string>& tabs) {
    std::string o;
    for (size_t i = 0; i < x.size();) {
        if (x[i] == '<') {
            const size_t e = x.find('>', i);
            if (e == std::string::npos) break;
            size_t a = i + 1;
            const bool closing = a < e && x[a] == '/';
            if (closing) a++;
            size_t b = a;
            while (b < e && x[b] != ' ' && x[b] != '/' && x[b] != '\t' && x[b] != '\r' && x[b] != '\n') b++;
            const std::string tag = sys::lower(x.substr(a, b - a));
            if (!closing && (tag == "script" || tag == "style")) {
                const size_t end = sys::lower(x).find("</" + tag, e);
                i = end == std::string::npos ? x.size() : end;
                continue;
            }
            const bool ends = closing || x[e - 1] == '/' || tag == "br";
            if (ends && breaks.count(tag)) o += '\n';
            else if (ends && tabs.count(tag)) o += '\t';
            i = e + 1;
        } else if (x[i] == '&') {
            const size_t e = x.find(';', i);
            if (e != std::string::npos && e - i < 10) { o += entity(x.substr(i + 1, e - i - 1)); i = e + 1; }
            else o += x[i++];
        } else o += x[i++];
    }
    return o;
}

// one member of a zip-based document
bool member(const std::string& zip, const std::string& name, std::string& out) {
    unsigned long code = 1;
    out.clear();
    return sys::runCapture(systemTar(), "-xOf \"" + zip + "\" \"" + name + "\"", "", out, code, 60000) && code == 0;
}

// <tag ...>inside</tag>, one after the other
bool element(const std::string& x, size_t& pos, const std::string& tag, std::string& attrs, std::string& inside) {
    for (;;) {
        const size_t a = x.find("<" + tag, pos);
        if (a == std::string::npos) return false;
        const size_t after = a + tag.size() + 1;
        if (after >= x.size()) return false;
        if (x[after] != ' ' && x[after] != '>' && x[after] != '/') { pos = after; continue; }
        const size_t e = x.find('>', after);
        if (e == std::string::npos) return false;
        attrs = x.substr(after, e - after);
        if (!attrs.empty() && attrs.back() == '/') { inside.clear(); pos = e + 1; return true; }
        const size_t end = x.find("</" + tag + ">", e);
        if (end == std::string::npos) return false;
        inside = x.substr(e + 1, end - e - 1);
        pos = end + tag.size() + 3;
        return true;
    }
}

bool workbook(const std::string& zip, std::vector<Part>& out) {
    std::string shared, sheet, attrs, inside;
    std::vector<std::string> strings;
    if (member(zip, "xl/sharedStrings.xml", shared))
        for (size_t p = 0; element(shared, p, "si", attrs, inside);) strings.push_back(plainOf(inside, {}, {}));
    for (int n = 1; n <= 100 && member(zip, "xl/worksheets/sheet" + std::to_string(n) + ".xml", sheet); n++) {
        std::string text, row;
        for (size_t p = 0; element(sheet, p, "row", attrs, row) && text.size() < 2000000;) {
            std::string line, cellAttrs, cell;
            for (size_t q = 0; element(row, q, "c", cellAttrs, cell);) {
                std::string v, va;
                size_t r = 0;
                if (cellAttrs.find("t=\"inlineStr\"") != std::string::npos) v = plainOf(cell, {}, {});
                else if (element(cell, r, "v", va, v) && cellAttrs.find("t=\"s\"") != std::string::npos) {
                    const size_t i = (size_t)strtoull(v.c_str(), nullptr, 10);
                    v = i < strings.size() ? strings[i] : "";
                } else v = plainOf(v, {}, {});
                if (!v.empty()) line += (line.empty() ? "" : "\t") + v;
            }
            if (!line.empty()) text += line + "\n";
        }
        out.push_back({"sheet " + std::to_string(n), text});
    }
    return !out.empty();
}

bool zipped(const std::string& path, const std::string& ext, std::vector<Part>& out) {
    // tar.exe does not read every letter a file name may have: such a file is read through a copy
    std::string zip = path, copy;
    for (unsigned char c : path) if (c >= 128) {
        const std::string dir = sys::join(sys::dataDir(), "tmp");
        sys::makeDirs(dir);
        copy = sys::join(dir, "doc-" + sys::randomHex(6) + ".zip");
        for (unsigned char d : copy) if (d >= 128) copy.clear();
        if (!copy.empty() && CopyFileW(sys::widen(path).c_str(), sys::widen(copy).c_str(), FALSE)) zip = copy;
        break;
    }
    bool ok = false;
    std::string x;
    if (ext == "docx") {
        if ((ok = member(zip, "word/document.xml", x))) out.push_back({"", plainOf(x, {"w:p", "w:br", "w:tr"}, {"w:tab", "w:tc"})});
    } else if (ext == "odt") {
        if ((ok = member(zip, "content.xml", x))) out.push_back({"", plainOf(x, {"text:p", "text:h", "table:table-row"}, {"text:tab", "table:table-cell"})});
    } else if (ext == "pptx") {
        for (int n = 1; n <= 500 && member(zip, "ppt/slides/slide" + std::to_string(n) + ".xml", x); n++) {
            out.push_back({"slide " + std::to_string(n), plainOf(x, {"a:p", "a:br"}, {})});
            ok = true;
        }
    } else ok = workbook(zip, out);
    if (!copy.empty()) sys::removeFile(copy);
    return ok;
}
}  // namespace

bool readable(const std::string& path) {
    const std::string e = extOf(path);
    return kPlain.count(e) || kPacked.count(e) || e == "html" || e == "htm";
}
bool packed(const std::string& path) { return kPacked.count(extOf(path)) != 0; }

bool textOf(const std::string& path, std::vector<Part>& out, std::string& err, std::string* title) {
    out.clear();
    const std::string e = extOf(path);
    if (!readable(path)) { err = "this kind of file cannot be read as text"; return false; }
    if (sys::fileSize(path) > (kPacked.count(e) ? 60ull : 4ull) * 1024 * 1024) { err = "the file is too large"; return false; }
    if (e == "doc" || e == "rtf" || e == "fb2" || e == "fbz") {
        std::string data, name;
        if (e == "fbz") {                                  // the book inside the zip
            std::string zip = path, copy;
            for (unsigned char c : path) if (c >= 128) {
                const std::string dir = sys::join(sys::dataDir(), "tmp");
                sys::makeDirs(dir);
                copy = sys::join(dir, "book-" + sys::randomHex(6) + ".zip");
                if (CopyFileW(sys::widen(path).c_str(), sys::widen(copy).c_str(), FALSE)) zip = copy;
                break;
            }
            unsigned long code = 1;
            const bool ran = sys::runCapture(systemTar(), "-xOf \"" + zip + "\"", "", data, code, 60000);
            if (!copy.empty()) sys::removeFile(copy);
            if (!ran || code != 0) { err = "the packed book cannot be opened"; return false; }
        } else if (!sys::readFile(path, data)) { err = "the file cannot be read"; return false; }
        // files named .doc are often something else inside
        if (e == "rtf" || (e == "doc" && data.compare(0, 5, "{\\rtf") == 0)) out.push_back({"", books::rtf(data)});
        else if (e == "doc" && data.find('<') < 100) out.push_back({"", plainOf(decode(data), {"p", "br", "div", "li", "tr", "h1", "h2", "h3"}, {"td", "th"})});
        else if (e == "doc") return books::doc(data, out, err);
        else {
            if (!books::fb2(data, out, name, err)) return false;
            if (title) *title = name;
        }
        return true;
    }
    if (e == "pdf") {
        std::string data;
        std::vector<std::string> pages;
        if (!sys::readFile(path, data)) { err = "the file cannot be read"; return false; }
        if (!pdf::text(data, pages, err)) return false;
        for (size_t i = 0; i < pages.size(); i++)
            if (!sys::trim(pages[i]).empty()) out.push_back({"page " + std::to_string(i + 1), pages[i]});
        return true;
    }
    if (kPacked.count(e)) {
        if (!zipped(path, e, out)) { err = "the document cannot be opened"; return false; }
        return true;
    }
    std::string s;
    if (!sys::readFile(path, s)) { err = "the file cannot be read"; return false; }
    s = decode(s);
    if (s.find('\0') != std::string::npos) { err = "the file is not a text"; return false; }
    if (e == "html" || e == "htm") s = plainOf(s, {"p", "br", "div", "li", "tr", "h1", "h2", "h3", "h4", "title"}, {"td", "th"});
    out.push_back({"", s});
    return true;
}

bool plain(const std::string& path, std::string& out, std::string& err, size_t most) {
    std::vector<Part> parts;
    std::string title;
    if (!textOf(path, parts, err, &title)) return false;
    out = title.empty() ? "" : title + "\n\n";
    for (auto& p : parts) {
        out += (p.place.empty() ? "" : "--- " + p.place + "\n") + p.text + "\n";
        if (most && out.size() > most) {
            size_t cut = most;
            while (cut && (out[cut] & 0xC0) == 0x80) cut--;
            out.resize(cut);
            out += "\n[the rest is cut off]";
            break;
        }
    }
    return true;
}

std::string lower(const std::string& utf8) {
    std::wstring w = sys::widen(utf8);
    if (!w.empty()) CharLowerBuffW(&w[0], (DWORD)w.size());
    return sys::narrow(w);
}

std::vector<std::string> words(const std::string& utf8) {
    std::wstring w = sys::widen(utf8), cur;
    if (!w.empty()) CharLowerBuffW(&w[0], (DWORD)w.size());
    std::vector<std::string> out;
    for (size_t i = 0; i <= w.size(); i++) {
        if (i < w.size() && IsCharAlphaNumericW(w[i])) cur += w[i];
        else if (!cur.empty()) { out.push_back(sys::narrow(cur)); cur.clear(); }
    }
    return out;
}

namespace {
// word endings count for little: "invoices" finds "invoice", in any alphabet
std::string stem(const std::string& word) {
    std::wstring w = sys::widen(word);
    if (w.size() > 6) w.resize(w.size() - 2 > 6 ? 6 + (w.size() - 8) / 2 : 6);
    else if (w.size() > 4) w.resize(w.size() - 1);
    return sys::narrow(w);
}
struct Chunk { std::string place, text; std::map<std::string, int> count; int length = 0; };
struct Cached { unsigned long long size = 0, time = 0; std::vector<Chunk> chunks; std::string why; };
std::mutex g_m;
std::map<std::string, Cached> g_cache;                   // the files read so far (g_m)

unsigned long long writeTime(const std::string& path) {
    WIN32_FILE_ATTRIBUTE_DATA d = {};
    if (!GetFileAttributesExW(sys::widen(path).c_str(), GetFileExInfoStandard, &d)) return 0;
    return (unsigned long long)d.ftLastWriteTime.dwHighDateTime << 32 | d.ftLastWriteTime.dwLowDateTime;
}

// pieces of about 1200 bytes, cut at line ends
void cut(const Part& part, std::vector<Chunk>& out) {
    const std::string& t = part.text;
    int line = 1;
    for (size_t p = 0; p < t.size();) {
        size_t q = std::min(t.size(), p + 1200);
        if (q < t.size()) {
            const size_t nl = t.rfind('\n', q), sp = t.rfind(' ', q);
            if (nl != std::string::npos && nl > p + 400) q = nl + 1;
            else if (sp != std::string::npos && sp > p + 400) q = sp + 1;
            else while (q > p && (t[q] & 0xC0) == 0x80) q--;
        }
        Chunk c;
        c.text = sys::trim(t.substr(p, q - p));
        const int lines = (int)std::count(t.begin() + p, t.begin() + q, '\n');
        c.place = !part.place.empty() ? part.place : "from line " + std::to_string(line);
        line += lines;
        for (auto& w : words(c.text)) { c.count[stem(w)]++; c.length++; }
        if (c.length) out.push_back(std::move(c));
        p = q;
    }
}
}  // namespace

Found search(const std::vector<std::string>& files, const std::vector<std::string>& names, const std::string& question,
             size_t most, const std::atomic<bool>& cancel) {
    Found f;
    std::set<std::string> terms;
    for (auto& w : words(question)) if (sys::widen(w).size() > 1) terms.insert(stem(w));
    std::lock_guard<std::mutex> g(g_m);
    struct Ref { const Chunk* c; size_t file; double score; };
    std::vector<Ref> all;
    std::map<std::string, int> holding;
    double length = 0;
    size_t held = 0;
    for (size_t i = 0; i < files.size() && !cancel; i++) {
        if (!readable(files[i])) continue;
        const unsigned long long size = sys::fileSize(files[i]), time = writeTime(files[i]);
        Cached& c = g_cache[files[i]];
        if (c.size != size || c.time != time || (!c.why.empty() && c.chunks.empty())) {
            c = Cached(); c.size = size; c.time = time;
            std::vector<Part> parts;
            if (textOf(files[i], parts, c.why)) for (auto& p : parts) cut(p, c.chunks);
        }
        if (!c.why.empty()) { f.unread++; if (f.why.size() < 600) f.why += names[i] + ": " + c.why + "\n"; continue; }
        f.files++;
        for (auto& ch : c.chunks) {
            all.push_back({&ch, i, 0});
            length += ch.length;
            for (auto& t : terms) if (ch.count.count(t)) holding[t]++;
            held += ch.text.size();
        }
        if (held > 60u * 1024 * 1024) { f.why += "the folder is too large: files after " + names[i] + " were not searched\n"; break; }
    }
    if (all.empty() || terms.empty()) return f;
    const double n = (double)all.size(), average = length / n;
    for (auto& r : all) {
        const std::set<std::string> name = [&] { std::set<std::string> s; for (auto& w : words(names[r.file])) s.insert(stem(w)); return s; }();
        for (auto& t : terms) {                                  // BM25, and a little for words in the file's name
            const auto it = r.c->count.find(t);
            const double weight = std::log(1 + (n - holding[t] + 0.5) / (holding[t] + 0.5));
            if (it != r.c->count.end()) r.score += weight * it->second * 2.2 / (it->second + 1.2 * (0.25 + 0.75 * r.c->length / average));
            if (name.count(t)) r.score += 0.5;
        }
    }
    std::stable_sort(all.begin(), all.end(), [](const Ref& a, const Ref& b) { return a.score > b.score; });
    for (size_t i = 0; i < all.size() && i < 10 && all[i].score > 0; i++) {
        const std::string block = "--- " + names[all[i].file] + ", " + all[i].c->place + "\n" + all[i].c->text + "\n\n";
        if (!f.passages.empty() && f.passages.size() + block.size() > most) break;
        f.passages += block;
        const std::string& file = names[all[i].file];
        if (std::none_of(f.hits.begin(), f.hits.end(), [&](const auto& h) { return h.first == file; })) f.hits.push_back({file, all[i].c->place});
    }
    return f;
}
}  // namespace docs
