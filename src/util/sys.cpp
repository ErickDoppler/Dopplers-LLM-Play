#include "util/sys.h"
#include <algorithm>
#include <bcrypt.h>
#include <shellapi.h>
#include <cstdio>
#include <io.h>
#include <mutex>
#include <thread>

namespace sys {

std::wstring widen(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
std::string narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
std::string exeDir() {
    static const std::string d = [] {
        wchar_t buf[MAX_PATH * 4];
        DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 4);
        std::wstring p(buf, n);
        return narrow(p.substr(0, p.find_last_of(L"\\/")));
    }();
    return d;
}
std::string join(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    std::string r = (a.back() == '\\' || a.back() == '/') ? a + b : a + "\\" + b;
    for (char& c : r) if (c == '/') c = '\\';
    return r;
}
std::string dataDir() { return join(exeDir(), "DATA"); }
std::string modelDir() { return join(exeDir(), "MODEL"); }
std::string outputDir() { return join(exeDir(), "OUTPUT"); }
std::string fileName(const std::string& p) {
    size_t k = p.find_last_of("\\/");
    return k == std::string::npos ? p : p.substr(k + 1);
}
std::string lower(std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
bool exists(const std::string& p) { return GetFileAttributesW(widen(p).c_str()) != INVALID_FILE_ATTRIBUTES; }
bool isDir(const std::string& p) {
    DWORD a = GetFileAttributesW(widen(p).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
bool makeDirs(const std::string& p) {
    std::wstring w = widen(p);
    for (size_t i = 1; i <= w.size(); i++) {
        if (i == w.size() || w[i] == L'\\' || w[i] == L'/') {
            std::wstring part = w.substr(0, i);
            if (part.size() == 2 && part[1] == L':') continue;
            CreateDirectoryW(part.c_str(), nullptr);
        }
    }
    return isDir(p);
}
bool readFile(const std::string& p, std::string& out) {
    FILE* f = _wfopen(widen(p).c_str(), L"rb");
    if (!f) return false;
    _fseeki64(f, 0, SEEK_END); long long n = _ftelli64(f); _fseeki64(f, 0, SEEK_SET);
    out.resize(n > 0 ? (size_t)n : 0);
    bool ok = n <= 0 || fread(&out[0], 1, (size_t)n, f) == (size_t)n;
    fclose(f); return ok;
}
bool writeFile(const std::string& p, const std::string& data) {
    size_t k = p.find_last_of("\\/");
    if (k != std::string::npos) makeDirs(p.substr(0, k));
    const std::string tmp = p + ".tmp";
    FILE* f = _wfopen(widen(tmp).c_str(), L"wb");
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fflush(f) == 0 && _commit(_fileno(f)) == 0 && ok;     // on disk before it replaces the old file: survives a power cut
    ok = fclose(f) == 0 && ok;
    if (ok) ok = MoveFileExW(widen(tmp).c_str(), widen(p).c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(widen(tmp).c_str());
    return ok;
}
bool removeFile(const std::string& p) { return DeleteFileW(widen(p).c_str()) != 0; }
void removeTree(const std::string& dir) {
    std::wstring w = widen(dir); w.push_back(0);
    SHFILEOPSTRUCTW op = {}; op.wFunc = FO_DELETE; op.pFrom = w.c_str();
    op.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    SHFileOperationW(&op);
}
unsigned long long fileSize(const std::string& p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(widen(p).c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((unsigned long long)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}
static void walk(const std::wstring& root, const std::wstring& rel, std::vector<std::string>& out, int depth) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((root + (rel.empty() ? L"" : L"\\" + rel) + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        std::wstring r = rel.empty() ? name : rel + L"/" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth > 0 && name[0] != L'.' && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) walk(root, r, out, depth - 1);
        } else out.push_back(narrow(r));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
void listFiles(const std::string& root, std::vector<std::string>& out, int maxDepth) { walk(widen(root), L"", out, maxDepth); }
std::string timestamp() {
    SYSTEMTIME t; GetLocalTime(&t);
    char b[32];
    snprintf(b, sizeof b, "%04d%02d%02d-%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return b;
}
double now() {
    LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
unsigned long long epoch() {
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return t / 10000000ull - 11644473600ull;
}
std::string humanSize(unsigned long long n) {
    char b[32];
    if (n >= 1000000000ull) snprintf(b, sizeof b, "%.1f GB", n / 1e9);
    else if (n >= 1000000ull) snprintf(b, sizeof b, "%.0f MB", n / 1e6);
    else if (n >= 1000) snprintf(b, sizeof b, "%.0f KB", n / 1e3);
    else snprintf(b, sizeof b, "%llu B", n);
    return b;
}
std::string randomHex(int bytes) {
    std::vector<unsigned char> v(bytes);
    if (BCryptGenRandom(nullptr, v.data(), (ULONG)v.size(), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) abort();
    std::string s; char h[3];
    for (unsigned char c : v) { snprintf(h, sizeof h, "%02x", c); s += h; }
    return s;
}
std::string base64(const std::string& d) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o; o.reserve((d.size() + 2) / 3 * 4);
    for (size_t i = 0; i < d.size(); i += 3) {
        unsigned v = (unsigned char)d[i] << 16;
        if (i + 1 < d.size()) v |= (unsigned char)d[i + 1] << 8;
        if (i + 2 < d.size()) v |= (unsigned char)d[i + 2];
        o += t[v >> 18]; o += t[(v >> 12) & 63];
        o += i + 1 < d.size() ? t[(v >> 6) & 63] : '=';
        o += i + 2 < d.size() ? t[v & 63] : '=';
    }
    return o;
}
BOOL startProcess(const wchar_t* exe, wchar_t* commandLine, DWORD flags, void* environment, const wchar_t* directory,
                  STARTUPINFOW* si, PROCESS_INFORMATION* pi) {
    std::vector<HANDLE> keep;
    for (HANDLE h : {si->hStdInput, si->hStdOutput, si->hStdError})
        if (h && h != INVALID_HANDLE_VALUE && std::find(keep.begin(), keep.end(), h) == keep.end()) keep.push_back(h);
    if (!(si->dwFlags & STARTF_USESTDHANDLES) || keep.empty())
        return CreateProcessW(exe, commandLine, nullptr, nullptr, FALSE, flags, environment, directory, si, pi);
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> storage(size);
    LPPROC_THREAD_ATTRIBUTE_LIST list = (LPPROC_THREAD_ATTRIBUTE_LIST)storage.data();
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return FALSE;
    BOOL ok = UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, keep.data(), keep.size() * sizeof(HANDLE), nullptr, nullptr);
    if (ok) {
        STARTUPINFOEXW ex = {};
        ex.StartupInfo = *si;
        ex.StartupInfo.cb = sizeof ex;
        ex.lpAttributeList = list;
        ok = CreateProcessW(exe, commandLine, nullptr, nullptr, TRUE, flags | EXTENDED_STARTUPINFO_PRESENT, environment, directory, &ex.StartupInfo, pi);
    }
    DeleteProcThreadAttributeList(list);
    return ok;
}

bool runCapture(const std::string& exe, const std::string& args, const std::string& cwd, std::string& out,
                unsigned long& exitCode, unsigned long timeoutMs) {
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si = {}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = wr; si.hStdError = wr;
    PROCESS_INFORMATION pi = {};
    std::wstring cl = widen("\"" + exe + "\" " + args), wcwd = widen(cwd);
    BOOL ok = startProcess(widen(exe).c_str(), &cl[0], CREATE_NO_WINDOW, nullptr, cwd.empty() ? nullptr : wcwd.c_str(), &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return false; }
    std::thread reader([&] { char buf[4096]; DWORD n; while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n) out.append(buf, n); });
    bool done = WaitForSingleObject(pi.hProcess, timeoutMs) == WAIT_OBJECT_0;
    if (!done) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, 5000); }
    reader.join();
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread); CloseHandle(rd);
    return done;
}
void log(const std::string& line) {
    static std::mutex m;
    std::lock_guard<std::mutex> g(m);
    makeDirs(join(dataDir(), "logs"));
    FILE* f = _wfopen(widen(join(dataDir(), "logs\\app.log")).c_str(), L"ab");
    if (!f) return;
    fprintf(f, "%s %s\r\n", timestamp().c_str(), line.c_str());
    fclose(f);
}

}  // namespace sys

namespace sys {

// length of the UTF-8 sequence starting at i, 0 when it is not valid
static size_t utf8Len(const std::string& s, size_t i) {
    const unsigned char c = (unsigned char)s[i];
    if (c < 0x80) return 1;
    const size_t n = c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
    if (!n || i + n > s.size()) return 0;
    for (size_t k = 1; k < n; k++) if (((unsigned char)s[i + k] & 0xC0) != 0x80) return 0;
    const unsigned char d = (unsigned char)s[i + 1];
    if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) return 0;
    return n;
}
bool validUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) { const size_t n = utf8Len(s, i); if (!n) return false; i += n; }
    return true;
}
std::string toUtf8(const std::string& s) {
    std::string o; o.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const size_t n = utf8Len(s, i);
        if (!n || s[i] == '\0') { o += '?'; i++; } else { o.append(s, i, n); i += n; }
    }
    return o;
}
bool unzip(const std::string& zip, const std::string& dest, std::string& err) {
    makeDirs(dest);
    wchar_t sysdir[MAX_PATH]; GetSystemDirectoryW(sysdir, MAX_PATH);
    const std::string tar = narrow(sysdir) + "\\tar.exe";     // ships with Windows 10 1803+
    std::string out; unsigned long code = 1;
    if (!runCapture(tar, "-xf \"" + zip + "\" -C \"" + dest + "\"", "", out, code, 600000)) {
        err = "cannot run tar.exe (needs Windows 10 version 1803 or newer)"; return false;
    }
    if (code != 0) { err = "could not unpack " + fileName(zip); log("tar: " + out); return false; }
    return true;
}

}  // namespace sys
