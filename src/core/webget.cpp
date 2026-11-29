#include "core/webget.h"
#include "util/sys.h"
#include <winhttp.h>
#include <algorithm>
#include <cstdio>

namespace webget {
namespace {
struct Handle { HINTERNET h = nullptr; ~Handle() { if (h) WinHttpCloseHandle(h); } };

struct Conn {
    Handle session, connect, request;
    int status = 0;
    std::string finalUrl, type;
    unsigned long long length = 0;
    bool open(const std::string& url, std::string& err) {
        const std::wstring w = sys::widen(url);
        URL_COMPONENTSW uc = {}; uc.dwStructSize = sizeof uc;
        wchar_t host[256] = L"", path[4096] = L"", extra[4096] = L"";
        uc.lpszHostName = host; uc.dwHostNameLength = 256;
        uc.lpszUrlPath = path; uc.dwUrlPathLength = 4096;
        uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 4096;
        if (!WinHttpCrackUrl(w.c_str(), 0, 0, &uc) || (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS)) {
            err = "not an http or https address"; return false;
        }
        // a plain program name: nothing about this PC or its user is sent
        session.h = WinHttpOpen(L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) DopplersLLMPlay/0.3", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
        if (session.h) { WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 30000); connect.h = WinHttpConnect(session.h, host, uc.nPort, 0); }
        std::wstring target = std::wstring(path) + extra;
        const size_t hash = target.find(L'#');
        if (hash != std::wstring::npos) target.erase(hash);
        if (connect.h) request.h = WinHttpOpenRequest(connect.h, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                      uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        if (!request.h) { err = "cannot open the connection"; return false; }
        DWORD decompress = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(request.h, WINHTTP_OPTION_DECOMPRESSION, &decompress, sizeof decompress);
        if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request.h, nullptr)) {
            err = "the request failed (error " + std::to_string(GetLastError()) + ")"; return false;
        }
        DWORD code = 0, n = sizeof code;
        WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &n, nullptr);
        status = (int)code;
        wchar_t buf[2048]; n = sizeof buf;
        if (WinHttpQueryOption(request.h, WINHTTP_OPTION_URL, buf, &n)) finalUrl = sys::narrow(buf);
        n = sizeof buf;
        if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_TYPE, nullptr, buf, &n, nullptr)) type = sys::lower(sys::narrow(buf));
        n = sizeof buf;
        if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, buf, &n, nullptr)) length = _wcstoui64(buf, nullptr, 10);
        return true;
    }
};

std::string entity(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        size_t e;
        if (s[i] == '&' && (e = s.find(';', i)) != std::string::npos && e - i <= 9) {
            const std::string n = s.substr(i + 1, e - i - 1);
            unsigned cp = 0;
            if (n == "amp") cp = '&'; else if (n == "lt") cp = '<'; else if (n == "gt") cp = '>';
            else if (n == "quot") cp = '"'; else if (n == "apos") cp = '\''; else if (n == "nbsp") cp = ' ';
            else if (n.size() > 1 && n[0] == '#') cp = (unsigned)strtoul(n.c_str() + (n[1] == 'x' || n[1] == 'X' ? 2 : 1), nullptr, n[1] == 'x' || n[1] == 'X' ? 16 : 10);
            if (cp && cp < 0x110000) {
                if (cp < 0x80) o += (char)cp;
                else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 63)); }
                else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63)); }
                else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 63)); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63)); }
                i = e; continue;
            }
        }
        o += s[i];
    }
    return o;
}
std::string percentDecode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16); i += 2;
        } else o += s[i];
    }
    return o;
}
}  // namespace

bool get(const std::string& url, size_t maxBytes, const std::atomic<bool>& cancel, Page& out, std::string& err) {
    Conn c;
    if (!c.open(url, err)) return false;
    out.status = c.status; out.finalUrl = c.finalUrl; out.type = c.type;
    std::vector<char> buf(65536);
    const double end = sys::now() + 90;
    for (;;) {
        if (cancel) { err = "cancelled"; return false; }
        if (sys::now() > end) { out.cut = true; break; }
        DWORD n = 0;
        if (!WinHttpReadData(c.request.h, buf.data(), (DWORD)buf.size(), &n)) { err = "the connection was lost"; return false; }
        if (!n) break;
        out.body.append(buf.data(), std::min<size_t>(n, maxBytes - out.body.size()));
        if (out.body.size() >= maxBytes) { out.cut = true; break; }
    }
    return true;
}

bool save(const std::string& url, const std::string& file, const std::atomic<bool>& cancel,
          const std::function<void(unsigned long long, unsigned long long)>& progress, std::string& finalUrl, std::string& err) {
    Conn c;
    if (!c.open(url, err)) return false;
    finalUrl = c.finalUrl;
    if (c.status != 200) { err = "the server answered " + std::to_string(c.status); return false; }
    const std::string part = file + ".part";
    FILE* f = _wfopen(sys::widen(part).c_str(), L"wb");
    if (!f) { err = "cannot write to that folder"; return false; }
    std::vector<char> buf(1 << 20);
    unsigned long long have = 0;
    bool ok = true;
    for (;;) {
        if (cancel) { err = "cancelled"; ok = false; break; }
        DWORD n = 0;
        if (!WinHttpReadData(c.request.h, buf.data(), (DWORD)buf.size(), &n)) { err = "the connection was lost"; ok = false; break; }
        if (!n) break;
        if (fwrite(buf.data(), 1, n, f) != n) { err = "disk write failed (disk full?)"; ok = false; break; }
        have += n;
        progress(have, c.length);
    }
    if (fclose(f) != 0 && ok) { err = "disk write failed (disk full?)"; ok = false; }
    if (ok && c.length && have != c.length && c.type.find("text/") == std::string::npos) { err = "incomplete download"; ok = false; }
    if (ok && !MoveFileExW(sys::widen(part).c_str(), sys::widen(file).c_str(), 0)) { err = "the file exists already or cannot be written"; ok = false; }
    if (!ok) sys::removeFile(part);
    return ok;
}

std::string searchUrl(const std::string& base, const std::string& query) {
    std::string o = base;
    char b[4];
    for (unsigned char c : query) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.') o += (char)c;
        else if (c == ' ') o += '+';
        else { snprintf(b, sizeof b, "%%%02X", c); o += b; }
    }
    return o;
}

std::string hostOf(const std::string& url) {
    size_t a = url.find("://");
    if (a == std::string::npos) return "";
    a += 3;
    std::string h = url.substr(a, url.find_first_of("/?#", a) - a);
    const size_t at = h.rfind('@');
    return at == std::string::npos ? h : h.substr(at + 1);
}

std::string htmlToText(const std::string& html) {
    std::string o;
    const std::string low = sys::lower(html);
    bool space = false;
    for (size_t i = 0; i < html.size();) {
        if (html[i] == '<') {
            bool skipped = false;
            for (const char* tag : {"script", "style", "svg", "noscript", "head"}) {
                const std::string open = std::string("<") + tag;
                if (low.compare(i, open.size(), open) == 0 && i + open.size() < low.size() && !isalnum((unsigned char)low[i + open.size()])) {
                    const size_t e = low.find(std::string("</") + tag, i);
                    const size_t g = e == std::string::npos ? e : low.find('>', e);
                    i = g == std::string::npos ? html.size() : g + 1;
                    skipped = true; break;
                }
            }
            if (skipped) continue;
            if (low.compare(i, 4, "<!--") == 0) { const size_t e = low.find("-->", i); i = e == std::string::npos ? html.size() : e + 3; continue; }
            const size_t e = html.find('>', i);
            if (e == std::string::npos) break;
            const std::string t = low.substr(i + 1, std::min<size_t>(e - i - 1, 12));
            bool line = false;
            for (const char* n : {"br", "p", "/p", "div", "/div", "li", "tr", "/h", "h1", "h2", "h3", "h4", "ul", "/ul", "pre"})
                line |= t.rfind(n, 0) == 0;
            if (line && !o.empty() && o.back() != '\n') { o += '\n'; if (t.rfind("li", 0) == 0) o += "- "; }
            space = true; i = e + 1; continue;
        }
        const char c = html[i++];
        if (isspace((unsigned char)c)) { space = true; continue; }
        if (space && !o.empty() && o.back() != '\n' && o.back() != ' ') o += ' ';
        space = false; o += c;
    }
    return entity(o);
}

std::vector<Hit> parseResults(const std::string& html) {
    std::vector<Hit> out;
    size_t p = 0;
    while (out.size() < 8 && (p = html.find("result__a", p)) != std::string::npos) {
        const size_t open = html.rfind('<', p), close = html.find('>', p);
        const size_t end = close == std::string::npos ? close : html.find("</a>", close);
        if (open == std::string::npos || end == std::string::npos) break;
        const std::string tag = html.substr(open, close - open);
        p = end;
        const size_t h = tag.find("href=\"");
        if (h == std::string::npos) continue;
        std::string url = entity(tag.substr(h + 6, tag.find('"', h + 6) - h - 6));
        const size_t u = url.find("uddg=");                       // the engine wraps addresses in its own redirect
        if (u != std::string::npos) url = percentDecode(url.substr(u + 5, url.find('&', u) - u - 5));
        if (url.rfind("//", 0) == 0) url = "https:" + url;
        if (url.rfind("http", 0) != 0 || url.find("duckduckgo.com/y.js") != std::string::npos) continue;   // adverts
        Hit hit;
        hit.url = url;
        hit.title = sys::trim(htmlToText(html.substr(close + 1, end - close - 1)));
        const size_t s = html.find("result__snippet", end), next = html.find("result__a", end);
        if (s != std::string::npos && (next == std::string::npos || s < next)) {
            const size_t a = html.find('>', s), b = a == std::string::npos ? a : html.find("</a>", a);
            if (b != std::string::npos) hit.snippet = sys::trim(htmlToText(html.substr(a + 1, b - a - 1)));
        }
        out.push_back(hit);
    }
    return out;
}

}  // namespace webget
