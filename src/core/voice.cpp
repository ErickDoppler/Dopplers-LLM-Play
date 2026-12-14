#include "core/voice.h"
#include "core/settings.h"
#include "util/sys.h"
#include <winsock2.h>
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <mutex>

namespace voice {
namespace {
std::mutex g_one;                                  // one recording at a time: it takes all the threads it gets
std::string engine() { return sys::join(sys::dataDir(), "whisper\\whisper-cli.exe"); }
std::string model() { return sys::join(sys::modelDir(), "whisper\\ggml-large-v3-turbo-q5_0.bin"); }

int threads() {
    SYSTEM_INFO si; GetSystemInfo(&si);
    return std::max(2, std::min(16, (int)si.dwNumberOfProcessors / 2));
}
// the model for hands-free listening: a small one when there is one, it is several times quicker
std::string listeningModel() {
    for (const char* small : {"ggml-small-q5_1.bin", "ggml-base-q5_1.bin"})
        if (sys::exists(sys::join(sys::modelDir(), std::string("whisper\\") + small))) return small;
    return "ggml-large-v3-turbo-q5_0.bin";
}

// whisper-server with the model loaded, on this PC only; it ends with the program
struct Resident { HANDLE process = nullptr, job = nullptr; int port = 0; std::string model; } g_res;

void residentStop() {
    if (g_res.process) { TerminateProcess(g_res.process, 0); WaitForSingleObject(g_res.process, 3000); CloseHandle(g_res.process); }
    if (g_res.job) CloseHandle(g_res.job);
    g_res = Resident();
}
bool listensAt(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool ok = connect(s, (sockaddr*)&a, sizeof a) == 0;
    closesocket(s);
    return ok;
}
int freePort() {
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return 0;
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int size = sizeof a, port = 0;
    if (bind(s, (sockaddr*)&a, sizeof a) == 0 && getsockname(s, (sockaddr*)&a, &size) == 0) port = ntohs(a.sin_port);
    closesocket(s);
    return port;
}
bool residentStart() {
    const std::string use = listeningModel();
    if (g_res.process && g_res.model == use && WaitForSingleObject(g_res.process, 0) == WAIT_TIMEOUT) return true;
    residentStop();
    const std::string dir = sys::join(sys::dataDir(), "whisper"), exe = sys::join(dir, "whisper-server.exe");
    const int port = freePort();
    if (!port || !sys::exists(exe)) return false;
    std::wstring line = L"\"" + sys::widen(exe) + L"\" " + sys::widen("-m \"..\\..\\MODEL\\whisper\\" + use + "\" -l auto -ac 512 -bs 1 -bo 1 -t " +
                        std::to_string(threads()) + " --host 127.0.0.1 --port " + std::to_string(port));
    STARTUPINFOW si{}; si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &line[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, sys::widen(dir).c_str(), &si, &pi)) return false;
    g_res.job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g_res.job, JobObjectExtendedLimitInformation, &limit, sizeof limit);
    AssignProcessToJobObject(g_res.job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    g_res.process = pi.hProcess; g_res.port = port; g_res.model = use;
    for (int i = 0; i < 300; ++i) {                 // it answers once the model is in
        if (listensAt(port)) return true;
        if (WaitForSingleObject(g_res.process, 100) != WAIT_TIMEOUT) break;
    }
    sys::log("voice: whisper-server did not start");
    residentStop();
    return false;
}
bool residentRead(const std::string& wav, const std::string& language, const std::string& prompt, std::string& out) {
    const std::string mark = "----dlp" + sys::randomHex(8);
    std::string body = "--" + mark + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"a.wav\"\r\nContent-Type: audio/wav\r\n\r\n" + wav + "\r\n";
    auto field = [&](const char* name, const std::string& value) {
        body += "--" + mark + "\r\nContent-Disposition: form-data; name=\"" + name + "\"\r\n\r\n" + value + "\r\n";
    };
    field("response_format", "text");
    field("language", language);
    if (!prompt.empty()) field("prompt", prompt);
    body += "--" + mark + "--\r\n";
    HINTERNET session = WinHttpOpen(L"DopplersLLMPlay", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    HINTERNET link = session ? WinHttpConnect(session, L"127.0.0.1", (INTERNET_PORT)g_res.port, 0) : nullptr;
    HINTERNET request = link ? WinHttpOpenRequest(link, L"POST", L"/inference", nullptr, nullptr, nullptr, 0) : nullptr;
    bool ok = false;
    if (request) {
        WinHttpSetTimeouts(request, 5000, 5000, 30000, 60000);
        const std::wstring type = L"Content-Type: multipart/form-data; boundary=" + sys::widen(mark);
        DWORD status = 0, size = sizeof status;
        ok = WinHttpSendRequest(request, type.c_str(), (DWORD)-1, &body[0], (DWORD)body.size(), (DWORD)body.size(), 0) &&
             WinHttpReceiveResponse(request, nullptr) &&
             WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr) && status == 200;
        out.clear();
        char part[4096]; DWORD got = 0;
        while (ok && WinHttpReadData(request, part, sizeof part, &got) && got) out.append(part, got);
    }
    for (HINTERNET h : {request, link, session}) if (h) WinHttpCloseHandle(h);
    return ok;
}
// one line per stretch of speech
std::string joined(const std::string& heard) {
    std::string text;
    for (size_t p = 0; p < heard.size();) {
        size_t q = heard.find('\n', p);
        if (q == std::string::npos) q = heard.size();
        const std::string line = sys::trim(heard.substr(p, q - p));
        p = q + 1;
        if (line.empty() || line == "[BLANK_AUDIO]") continue;
        text += (text.empty() ? "" : " ") + line;
    }
    return text;
}
}

void keep(bool on) {
    std::lock_guard<std::mutex> g(g_one);
    if (on && ready()) residentStart();
    else residentStop();
}

bool ready() { return sys::exists(engine()) && sys::exists(model()); }

bool transcribe(const std::string& wav, std::string& text, std::string& err, const std::string& hint, bool quick) {
    if (!ready()) { err = "voice input needs two downloads: Settings > Models > Downloads"; return false; }
    if (wav.size() < 44 || wav.compare(0, 4, "RIFF") != 0 || wav.compare(8, 4, "WAVE") != 0) { err = "this is not a recording"; return false; }
    std::lock_guard<std::mutex> g(g_one);
    std::string word, prompt;
    for (char c : hint) if ((unsigned char)c >= 128 || isalnum((unsigned char)c) || c == ' ' || c == '-' || c == ',') word += c;
    // a whole sentence: a bare name as the hint is taken as said already and left out of the text
    if (!word.empty()) prompt = "A talk with an assistant called " + word.substr(0, 200) + ".";
    // told the language, it does not have to find it out first, which saves about a second
    std::string language = Settings::get().str("speech_lang");
    if (language.size() != 2) language = "auto";
    // finding the language out by itself, the reader now and then takes Ukrainian for Russian: what came out in Cyrillic
    // without a single letter that only Ukrainian has is read once more, told that it is Ukrainian
    const bool noRussian = Settings::get().str("no_russian") != "off";
    if (noRussian && language == "ru") language = "uk";
    auto soundsRussian = [&](const std::string& said) {
        if (!noRussian || language != "auto") return false;
        bool cyrillic = false;
        for (size_t i = 0; i + 1 < said.size(); i++) {
            const unsigned char a = said[i], b = said[i + 1];
            if (a != 0xD0 && a != 0xD1 && a != 0xD2) continue;
            cyrillic = true;                                  // і ї є ґ, small and capital
            if ((a == 0xD1 && (b == 0x96 || b == 0x97 || b == 0x94)) || (a == 0xD0 && (b == 0x86 || b == 0x87 || b == 0x84)) ||
                (a == 0xD2 && (b == 0x90 || b == 0x91))) return false;
        }
        return cyrillic;
    };
    // the loaded model hears 10 seconds at a time: longer talk goes the slow way below
    if (quick && wav.size() <= 44 + 320000 && residentStart()) {
        std::string heard;
        if (residentRead(wav, language, prompt, heard)) {
            text = joined(heard);
            if (soundsRussian(text) && residentRead(wav, "uk", prompt, heard)) text = joined(heard);
            return true;
        }
        residentStop();
    }
    const std::string dir = sys::join(sys::dataDir(), "voice"), name = sys::randomHex(6) + ".wav", file = sys::join(dir, name);
    sys::makeDirs(dir);
    if (!sys::writeFile(file, wav)) { err = "the recording cannot be saved"; return false; }
    std::string out, use = "ggml-large-v3-turbo-q5_0.bin", more;
    if (quick) {
        use = listeningModel();
        // the model looks at 30 seconds by default: a short clip needs far less (50 steps a second)
        const int steps = (int)((wav.size() - 44) / 32000.0 * 50) + 128;
        more = " -bs 1 -bo 1 -ac " + std::to_string(std::max(512, std::min(1500, steps)));
    }
    if (!prompt.empty()) more += " --prompt \"" + prompt + "\"";
    unsigned long code = 1;
    // the model's path relative to the folder: the program does not read every letter a folder name may have
    const bool ran = sys::runCapture(engine(), "-m \"..\\..\\MODEL\\whisper\\" + use + "\" -f \"" + name + "\" -l " + language + " -nt -np" + more + " -otxt -of \"" +
                                     name + "\" -t " + std::to_string(threads()), dir, out, code, 300000);
    std::string heard;
    const bool have = sys::readFile(file + ".txt", heard);
    sys::removeFile(file);
    sys::removeFile(file + ".txt");
    if (!ran || code != 0 || !have) { sys::log("voice: whisper failed (" + std::to_string(code) + "): " + out.substr(0, 2000)); err = "the speech could not be read"; return false; }
    text = sys::toUtf8(joined(heard));
    if (soundsRussian(text)) {                                // the long way, once more, as Ukrainian
        std::string again;
        if (sys::writeFile(file, wav) &&
            sys::runCapture(engine(), "-m \"..\\..\\MODEL\\whisper\\" + use + "\" -f \"" + name + "\" -l uk -nt -np" + more + " -otxt -of \"" + name + "\" -t " +
                                          std::to_string(threads()), dir, out, code, 300000) &&
            code == 0 && sys::readFile(file + ".txt", again)) text = sys::toUtf8(joined(again));
        sys::removeFile(file);
        sys::removeFile(file + ".txt");
    }
    return true;
}
}  // namespace voice
