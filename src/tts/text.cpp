#include "tts/text.h"
#include "core/pdf.h"
#include "util/sys.h"
#include <windows.h>

namespace tts {
namespace {
std::wstring normalized(const std::wstring& s, NORM_FORM form) {
    if (s.empty()) return s;
    int n = NormalizeString(form, s.data(), (int)s.size(), nullptr, 0);
    for (int i = 0; i < 4 && n > 0; i++) {
        std::wstring out((size_t)n, 0);
        const int got = NormalizeString(form, s.data(), (int)s.size(), &out[0], n);
        if (got > 0) { out.resize((size_t)got); return out; }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) break;
        n = -got;
    }
    return s;
}
bool space(wchar_t c) {
    return (c >= 9 && c <= 13) || (c >= 0x1c && c <= 0x20) || c == 0x85 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
           c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000;
}
}  // namespace

std::string gunzip(const std::string& in) {
    const auto byte = [&](size_t i) { return i < in.size() ? (unsigned char)in[i] : 0; };
    if (in.size() < 18 || byte(0) != 0x1f || byte(1) != 0x8b || byte(2) != 8) return std::string();
    const int flags = byte(3);
    size_t at = 10;
    if (flags & 4) at += 2 + byte(at) + (byte(at + 1) << 8);
    for (int name : {8, 16})                            // the file's name and a comment, each ended by a zero
        if (flags & name) { while (at < in.size() && in[at]) at++; at++; }
    if (flags & 2) at += 2;
    return at < in.size() ? pdf::unpack(in.substr(at, in.size() - at - 8)) : std::string();
}
std::wstring wide(const std::string& s) { return sys::widen(s); }
std::string utf8(const std::wstring& s) { return sys::narrow(s); }
std::wstring nfc(const std::wstring& s) { return normalized(s, NormalizationC); }
std::wstring nfd(const std::wstring& s) { return normalized(s, NormalizationD); }
std::wstring lowered(std::wstring s) { if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size()); return s; }
std::wstring uppered(std::wstring s) { if (!s.empty()) CharUpperBuffW(&s[0], (DWORD)s.size()); return s; }
bool isLetter(wchar_t c) {
    WORD type = 0;
    return GetStringTypeW(CT_CTYPE1, &c, 1, &type) && (type & C1_ALPHA);
}
bool isWordChar(wchar_t c) {
    WORD type = 0;
    return c == L'_' || (GetStringTypeW(CT_CTYPE1, &c, 1, &type) && (type & (C1_ALPHA | C1_DIGIT)));
}
std::wstring collapse(const std::wstring& s) {
    std::wstring out;
    bool gap = false;
    for (wchar_t c : s) {
        if (space(c)) { gap = !out.empty(); continue; }
        if (gap) out += L' ';
        gap = false;
        out += c;
    }
    return out;
}
std::wstring replaced(std::wstring s, const std::wstring& from, const std::wstring& to) {
    for (size_t at = 0; (at = s.find(from, at)) != std::wstring::npos; at += to.size()) s.replace(at, from.size(), to);
    return s;
}
std::wstring rewrite(const std::wstring& text, const std::wregex& re,
                     const std::function<bool(const std::wsmatch&, size_t, std::wstring&)>& say) {
    std::wstring out;
    std::wsmatch m;
    auto from = text.cbegin(), copied = text.cbegin();
    while (from != text.cend()) {
        const auto flags = from == text.cbegin() ? std::regex_constants::match_default : std::regex_constants::match_prev_avail;
        if (!std::regex_search(from, text.cend(), m, re, flags)) break;
        const size_t at = (size_t)(m[0].first - text.cbegin());
        std::wstring put;
        if (m.length(0) && say(m, at, put)) {
            out.append(copied, m[0].first);
            out += put;
            copied = from = m[0].second;
        } else from = m[0].first + 1;
    }
    out.append(copied, text.cend());
    return out;
}

}  // namespace tts
