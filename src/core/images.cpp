#include "core/images.h"
#include "core/engine.h"
#include "core/gpumon.h"
#include "core/loras.h"
#include "core/settings.h"
#include "util/sys.h"
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace {
std::string sdDir(const std::string& backend) { return sys::join(sys::dataDir(), "sd\\" + backend); }
std::string sdExe(const std::string& backend) { return sys::join(sdDir(backend), "sd-cli.exe"); }

// one argument as Windows programs read their command line
std::string quote(const std::string& s) {
    std::string o = "\"";
    size_t slashes = 0;
    for (char c : s) {
        if (c == '\\') { slashes++; continue; }
        if (c == '"') { o.append(slashes * 2 + 1, '\\'); o += '"'; }
        else { o.append(slashes, '\\'); o += c; }
        slashes = 0;
    }
    o.append(slashes * 2, '\\');
    return o + "\"";
}
std::string oneLine(std::string s) { for (auto& c : s) if ((unsigned char)c < 32) c = ' '; return sys::trim(s); }

// the sizes SDXL was trained on: other sizes give muddled pictures
struct Size { const char* shape; int w, h; };
const Size kSizes[] = {{"square", 1024, 1024}, {"portrait", 896, 1152}, {"landscape", 1152, 896}, {"wide", 1344, 768}, {"tall", 768, 1344}};

// Loads any picture Windows can read, fills a w x h frame with it (cropping the longer side) and writes a PNG.
// w = h = 0: only reports the size of the source.
bool pictureTo(const std::string& source, int& sw, int& sh, const std::string& out, int w, int h) {
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    IWICImagingFactory* f = nullptr; IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scaler = nullptr; IWICBitmapClipper* clip = nullptr; IWICFormatConverter* conv = nullptr;
    IWICStream* stream = nullptr; IWICBitmapEncoder* enc = nullptr; IWICBitmapFrameEncode* ef = nullptr;
    bool ok = false;
    do {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void**)&f))) break;
        if (FAILED(f->CreateDecoderFromFilename(sys::widen(source).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec))) break;
        if (FAILED(dec->GetFrame(0, &frame))) break;
        UINT a = 0, b = 0; frame->GetSize(&a, &b); sw = (int)a; sh = (int)b;
        if (!w || !h) { ok = a && b; break; }
        if (!a || !b || a > 20000 || b > 20000) break;
        const double k = std::max((double)w / a, (double)h / b);
        const UINT nw = std::max<UINT>(w, (UINT)std::ceil(a * k)), nh = std::max<UINT>(h, (UINT)std::ceil(b * k));
        if (FAILED(f->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(frame, nw, nh, WICBitmapInterpolationModeFant))) break;
        WICRect r = {(INT)((nw - w) / 2), (INT)((nh - h) / 2), w, h};
        if (FAILED(f->CreateBitmapClipper(&clip)) || FAILED(clip->Initialize(scaler, &r))) break;
        if (FAILED(f->CreateFormatConverter(&conv)) ||
            FAILED(conv->Initialize(clip, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) break;
        if (FAILED(f->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(sys::widen(out).c_str(), GENERIC_WRITE))) break;
        if (FAILED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || FAILED(enc->Initialize(stream, WICBitmapEncoderNoCache))) break;
        if (FAILED(enc->CreateNewFrame(&ef, nullptr)) || FAILED(ef->Initialize(nullptr)) || FAILED(ef->SetSize(w, h))) break;
        WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR; ef->SetPixelFormat(&pf);
        if (FAILED(ef->WriteSource(conv, nullptr)) || FAILED(ef->Commit()) || FAILED(enc->Commit())) break;
        ok = true;
    } while (false);
    for (IUnknown* u : {(IUnknown*)ef, (IUnknown*)enc, (IUnknown*)stream, (IUnknown*)conv, (IUnknown*)clip, (IUnknown*)scaler,
                        (IUnknown*)frame, (IUnknown*)dec, (IUnknown*)f}) if (u) u->Release();
    if (com) CoUninitialize();
    return ok;
}

// Bakery marks a graphics job in crash_guard.txt; a mark left behind makes its next run use the processor only ("safe
// mode") until a graphics job works again. A job this app ends itself (Stop, or the app is closed) is no crash, so its
// mark is removed. A real crash of Bakery keeps it.
std::string bakeryFlag() { return sys::join(sys::dataDir(), "bakery_job.txt"); }
bool isBakery(const std::string& exe) { return !exe.empty() && exe == Settings::get().str("bakery_path"); }
void removeBakeryMark(const std::string& exe) {
    const std::string mark = exe.substr(0, exe.find_last_of("\\/")) + "\\crash_guard.txt";
    std::string text;
    if (!sys::readFile(mark, text) || text.find("\ncrashed") != std::string::npos) return;      // it crashed by itself
    if (sys::removeFile(mark)) sys::log("Bakery job stopped by this app: its crash mark was removed");
}

// Runs a program, hands its output over as it comes, watches its graphics use.
bool runWatched(const std::string& exe, const std::string& args, const std::string& cwd, const std::atomic<bool>& cancel,
                const std::function<void(const std::string&)>& output, GpuWatch& gpu, unsigned long& code) {
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si = {}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = wr; si.hStdError = wr;
    PROCESS_INFORMATION pi = {};
    std::wstring cl = sys::widen(quote(exe) + " " + args);
    const BOOL ok = CreateProcessW(sys::widen(exe).c_str(), &cl[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                                   sys::widen(cwd).c_str(), &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return false; }
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    AssignProcessToJobObject(job, pi.hProcess);
    if (isBakery(exe)) sys::writeFile(bakeryFlag(), exe);       // stays when the app ends during the job
    gpu.start(pi.dwProcessId);
    ResumeThread(pi.hThread);
    char buf[8192];
    const double start = sys::now();
    bool stopped = false;
    for (;;) {
        DWORD avail = 0, got = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail &&
            ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &got, nullptr) && got) { output(std::string(buf, got)); continue; }
        if (WaitForSingleObject(pi.hProcess, 100) == WAIT_OBJECT_0) {
            while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail && ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &got, nullptr) && got)
                output(std::string(buf, got));
            break;
        }
        if (cancel || sys::now() - start > 3 * 3600) { TerminateJobObject(job, 1); WaitForSingleObject(pi.hProcess, 5000); stopped = true; break; }
    }
    if (isBakery(exe)) {
        if (stopped) removeBakeryMark(exe);
        sys::removeFile(bakeryFlag());
    }
    gpu.stop();
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(job); CloseHandle(rd); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return true;
}

std::string cpuName() {
    wchar_t b[256] = L""; DWORD n = sizeof b;
    RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, b, &n);
    return sys::narrow(b);
}

// A new log file for one run, and only the newest 60 are kept.
std::string newLog(const std::string& tag) {
    const std::string dir = sys::join(sys::dataDir(), "logs\\images");
    sys::makeDirs(dir);
    std::vector<std::string> files;
    sys::listFiles(dir, files, 0);
    std::sort(files.begin(), files.end());
    for (size_t i = 0; files.size() > 60 && i < files.size() - 60; i++) sys::removeFile(sys::join(dir, files[i]));
    return sys::join(dir, sys::timestamp() + "-" + tag + "-" + sys::randomHex(2) + ".log");
}
void append(const std::string& file, const std::string& text) {
    FILE* f = _wfopen(sys::widen(file).c_str(), L"ab");
    if (!f) return;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}
std::string header(const std::string& what) {
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    SYSTEM_INFO si; GetSystemInfo(&si);
    return what + "\ntime: " + sys::timestamp() + "\nprocessor: " + cpuName() + " (" + std::to_string(si.dwNumberOfProcessors) + " threads)\nmemory: " +
           sys::humanSize(ms.ullTotalPhys) + " total, " + sys::humanSize(ms.ullAvailPhys) + " free\ngraphics adapters:\n" + gpumon::adapters();
}

// the last meaningful complaint in the engine's output
std::string problem(const std::string& out) {
    std::string found;
    size_t p = 0;
    while (p < out.size()) {
        size_t e = out.find_first_of("\r\n", p);
        if (e == std::string::npos) e = out.size();
        const std::string line = sys::trim(out.substr(p, e - p)), l = sys::lower(line);
        p = e + 1;
        if (l.find("error") != std::string::npos || l.find("failed") != std::string::npos || l.find("out of memory") != std::string::npos) found = line;
    }
    return found.size() > 300 ? found.substr(0, 300) : found;
}

// "| 12/28 - 1.3it/s" -> 12, 28
bool lastStep(const std::string& s, int& n, int& m) {
    for (size_t k = s.rfind('/'); k != std::string::npos && k > 0; k = s.rfind('/', k - 1)) {
        size_t a = k; while (a > 0 && isdigit((unsigned char)s[a - 1])) a--;
        size_t b = k + 1; while (b < s.size() && isdigit((unsigned char)s[b])) b++;
        if (a == k || b == k + 1) continue;
        if (s.compare(b, 3, " - ") != 0) continue;
        n = atoi(s.c_str() + a); m = atoi(s.c_str() + k + 1);
        return m > 0 && n <= m;
    }
    return false;
}

images::Result runInternal(const images::Request& rq, const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& progress) {
    images::Result res;
    Settings& st = Settings::get();
    std::string why;
    if (!images::internalReady(&why)) { res.error = why; return res; }
    const std::string model = rq.model.empty() ? images::modelFile() : Engine::modelPath(rq.model), vae = images::vaeFile();
    if (!sys::exists(model)) { res.error = "there is no such image model: " + sys::fileName(model); return res; }
    res.model = sys::fileName(model);

    for (auto& s : kSizes) if (rq.shape == s.shape) { res.width = s.w; res.height = s.h; }
    std::string source;
    if (!rq.source.empty()) {
        int w = 0, h = 0;
        if (!pictureTo(rq.source, w, h, "", 0, 0)) { res.error = "the source picture cannot be read"; return res; }
        double best = 1e9;                                     // the trained size closest to the picture's shape
        for (auto& s : kSizes) { const double d = std::fabs(std::log((double)s.w / s.h) - std::log((double)w / h)); if (d < best) { best = d; res.width = s.w; res.height = s.h; } }
        if (rq.genWidth) { res.width = rq.genWidth; res.height = rq.genHeight; }
        source = rq.output + ".source.png";
        if (!pictureTo(rq.source, w, h, source, res.width, res.height)) { res.error = "the source picture cannot be prepared"; return res; }
    }
    if (!res.width) { res.width = res.height = 1024; }
    if (rq.genWidth) { res.width = rq.genWidth; res.height = rq.genHeight; }
    res.seed = rq.seed >= 0 ? rq.seed : (long long)(strtoull(sys::randomHex(4).c_str(), nullptr, 16) & 0x7FFFFFFF);

    int steps = std::max(1, std::min(150, st.num("image_steps")));
    double cfg = atof(st.str("image_cfg").c_str());
    std::string sampler = st.str("image_sampler"), scheduler = st.str("image_scheduler");
    std::string prompt = oneLine(rq.prompt), loraList;
    bool lcm = false;
    for (auto& l : loras::active(false)) {
        std::string name = l.file.substr(0, l.file.find_last_of('.'));
        char w[32]; snprintf(w, sizeof w, "%.2f", l.weight);
        prompt += " <lora:" + name + ":" + w + ">";
        loraList += "  " + l.file + " weight " + w + "\n";
        lcm |= sys::lower(name).find("lcm") != std::string::npos;
    }
    // fast ("turbo", "lightning", LCM) models and adapters need few steps and almost no guidance
    const std::string ml = sys::lower(res.model);
    if (lcm) { steps = 8; cfg = 1.5; sampler = "lcm"; scheduler = "discrete"; }
    else if (ml.find("turbo") != std::string::npos || ml.find("lightning") != std::string::npos) { steps = 6; cfg = 1.5; sampler = "euler_a"; scheduler = "discrete"; }

    const std::string want = sys::lower(st.str("image_backend"));
    std::vector<std::string> order;
    if (want == "cuda" || want == "vulkan" || want == "cpu") order = {want};
    else order = {"cuda", "vulkan", "cpu"};
    // what the user wants left out comes first: the earlier words weigh more
    res.negative = rq.avoid + (rq.avoid.empty() || st.str("image_negative").empty() ? "" : ", ") + st.str("image_negative");
    res.logFile = newLog("builtin");
    append(res.logFile, header("Dopplers LLM Play - built-in image generator"));
    const unsigned long long cardMemory = gpumon::mainAdapterMemory();
    const bool smallCard = cardMemory < 10ull * 1000 * 1000 * 1000;      // integrated graphics reports little own memory

    for (const std::string& backend : order) {
        if (cancel) break;
        if (!sys::exists(sdExe(backend))) { if (order.size() == 1) res.error = "the " + backend + " image engine is not installed: Settings > Images"; continue; }
        std::string devices; unsigned long dc = 1;
        sys::runCapture(sdExe(backend), "--list-devices", sdDir(backend), devices, dc, 60000);
        append(res.logFile, "\n--- backend " + backend + ", devices it reports (exit " + std::to_string(dc) + "):\n" + devices);
        // the device: the one that is the main adapter when several are listed
        std::string device = backend == "cpu" ? "cpu" : "";
        if (backend != "cpu") {
            const std::string prefix = backend == "cuda" ? "CUDA" : "Vulkan", main = gpumon::mainAdapter();
            size_t p = 0;
            while (p < devices.size()) {
                size_t e = devices.find('\n', p);
                if (e == std::string::npos) e = devices.size();
                const std::string line = sys::trim(devices.substr(p, e - p));
                p = e + 1;
                const size_t tab = line.find('\t');
                if (tab == std::string::npos || line.rfind(prefix, 0) != 0) continue;
                const std::string id = line.substr(0, tab);
                if (device.empty() || line.find(main) != std::string::npos) device = id;
            }
            if (device.empty()) { append(res.logFile, "no " + backend + " device: skipped\n"); if (order.size() == 1) res.error = "no " + backend + " graphics device was found"; continue; }
        }
        std::string args = "-M img_gen -m " + quote(model) + (vae.empty() ? "" : " --vae " + quote(vae)) +
                           " -p " + quote(prompt) + " -n " + quote(oneLine(res.negative)) +
                           " -W " + std::to_string(res.width) + " -H " + std::to_string(res.height) +
                           " --steps " + std::to_string(steps) + " --cfg-scale " + std::to_string(cfg) +
                           " --sampling-method " + quote(sampler) + " --scheduler " + quote(scheduler) +
                           " -s " + std::to_string(res.seed) + " -o " + quote(rq.output) + " --backend " + sys::lower(device) + " -v";
        // merged into the weights at load, adapters can run the graphics memory out: apply them while computing
        if (!loraList.empty()) args += " --lora-model-dir " + quote(loras::folder()) + " --lora-apply-mode at_runtime";
        // decoding in tiles: needed on small cards, and on Vulkan it is also far faster (83 s -> 2 s measured)
        if (smallCard || backend != "cuda") args += " --vae-tiling";
        if (!source.empty()) { char s[32]; snprintf(s, sizeof s, "%.2f", std::max(5, std::min(100, rq.strength)) / 100.0); args += " -i " + quote(source) + " --strength " + s; }
        append(res.logFile, "\nloras:\n" + (loraList.empty() ? std::string("  none\n") : loraList) + "command: sd-cli " + args + "\n\n--- engine output:\n");

        sys::removeFile(rq.output);
        std::string tail;
        GpuWatch gpu;
        unsigned long code = 1;
        const double t0 = sys::now();
        progress("loading the image model on " + std::string(backend == "cpu" ? "the processor" : device));
        const bool started = runWatched(sdExe(backend), args, sdDir(backend), cancel, [&](const std::string& chunk) {
            append(res.logFile, chunk);
            tail += chunk;
            if (tail.size() > 60000) tail.erase(0, tail.size() - 40000);
            int n = 0, m = 0;
            const std::string recent = tail.substr(tail.size() > 400 ? tail.size() - 400 : 0);
            if (lastStep(recent, n, m) && m == steps) progress("making the picture, step " + std::to_string(n) + " of " + std::to_string(m));
            else if (recent.find("decod") != std::string::npos) progress("finishing the picture");
        }, gpu, code);
        res.seconds = sys::now() - t0;
        res.backend = backend;
        const double peak = gpu.peakUse();
        res.gpuNote = backend == "cpu" ? "" : peak >= 0 && peak < 15 ? "warning: the graphics adapter was hardly used (see the log)" : "";
        char b[160];
        snprintf(b, sizeof b, "exit code 0x%lX after %.1f s", code, res.seconds);
        append(res.logFile, std::string("\n\n--- result: ") + b + "\n--- graphics use of the engine:\n" + gpu.summary() + gpu.timeline() +
                            (res.gpuNote.empty() ? "" : "WARNING: backend " + backend + " was chosen but the graphics adapter stayed idle.\n"));
        if (cancel) break;
        if (started && code == 0 && sys::fileSize(rq.output) > 1000) { res.ok = true; res.error.clear(); break; }
        const std::string p = problem(tail);
        res.error = "the image engine failed on " + backend + (p.empty() ? "" : ": " + p) + " (log: " + sys::fileName(res.logFile) + ")";
        sys::log(res.error);
    }
    if (!source.empty()) sys::removeFile(source);
    if (cancel) { res.ok = false; res.error = "stopped"; }
    return res;
}

images::Result runBakery(const images::Request& rq, const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& progress) {
    images::Result res;
    if (!images::bakeryReady()) { res.error = "Dopplers Bakery is not set up: Settings > Images"; return res; }
    const std::string exe = Settings::get().str("bakery_path"), dir = exe.substr(0, exe.find_last_of("\\/"));
    res.model = "Bakery"; res.backend = "bakery";
    res.width = res.height = 1024;
    for (auto& s : kSizes) if (rq.shape == s.shape) { res.width = s.w; res.height = s.h; }
    if (rq.genWidth) { res.width = rq.genWidth; res.height = rq.genHeight; }
    res.seed = rq.seed >= 0 ? rq.seed : (long long)(strtoull(sys::randomHex(4).c_str(), nullptr, 16) & 0x7FFFFFFF);
    std::string args = "image --prompt " + quote(oneLine(rq.prompt)) + " --width " + std::to_string(res.width) + " --height " + std::to_string(res.height) +
                       " --seed " + std::to_string(res.seed) + " --out " + quote(rq.output);
    res.negative = rq.avoid;
    if (!rq.avoid.empty()) args += " --negative " + quote(oneLine(rq.avoid));
    if (!rq.source.empty()) { char s[32]; snprintf(s, sizeof s, "%.2f", std::max(5, std::min(100, rq.strength)) / 100.0); args += " --init_image " + quote(rq.source) + " --denoise " + s; }
    {                                                    // the Krea settings; what is empty stays Bakery's own
        Settings& st = Settings::get();
        auto add = [&](const char* option, const std::string& value) { if (!value.empty()) args += std::string(" ") + option + " " + quote(value); };
        add("--backend", st.str("krea_backend"));
        add("--model", st.str("krea_model"));
        if (!st.str("krea_lora").empty()) { add("--lora", st.str("krea_lora")); add("--lora_strength", st.str("krea_lora_strength")); }
        if (st.num("krea_steps") > 0) add("--steps", st.str("krea_steps"));
        // Krea reads a negative prompt only with guidance above 1: raised when something is to be left out
        const double cfg = atof(st.str("krea_cfg").c_str());
        if (!rq.avoid.empty() && cfg <= 1) add("--cfg", "2");
        else if (cfg > 0) add("--cfg", st.str("krea_cfg"));
        add("--sampler", st.str("krea_sampler"));
        add("--scheduler", st.str("krea_scheduler"));
    }
    res.logFile = newLog("bakery");
    append(res.logFile, header("Dopplers LLM Play - Dopplers Bakery") + "program: " + exe + "\ncommand: " + args + "\n\n--- output:\n");
    sys::removeFile(rq.output);
    std::string tail;
    GpuWatch gpu;
    unsigned long code = 1;
    const double t0 = sys::now();
    progress("Bakery is starting");
    const bool started = runWatched(exe, args, dir, cancel, [&](const std::string& chunk) {
        append(res.logFile, chunk);
        tail += chunk;
        if (tail.size() > 20000) tail.erase(0, tail.size() - 10000);
        const size_t k = tail.rfind('[');                    // "\r[ 42%] status"
        if (k != std::string::npos && tail.find("%]", k) != std::string::npos && tail.find("%]", k) - k < 6) {
            const size_t e = tail.find_first_of("\r\n", k);
            progress("Bakery " + sys::trim(sys::toUtf8(tail.substr(k, e == std::string::npos ? e : e - k))));
        }
    }, gpu, code);
    res.seconds = sys::now() - t0;
    append(res.logFile, "\n\n--- exit code " + std::to_string(code) + " after " + std::to_string((int)res.seconds) + " s\n--- graphics use:\n" + gpu.summary() + gpu.timeline());
    if (cancel) { res.error = "stopped"; return res; }
    if (started && code == 0 && sys::fileSize(rq.output) > 1000) { res.ok = true; return res; }
    const std::string p = problem(tail);
    res.error = "Dopplers Bakery could not make the picture" + (p.empty() ? std::string() : ": " + sys::toUtf8(p)) + " (log: " + sys::fileName(res.logFile) + ")";
    sys::log(res.error);
    return res;
}

std::mutex g_one;                          // one picture, sound, video or model at a time
std::mutex g_statusMutex;

// the language model steps aside when a big model would not fit beside it
bool makeRoom(Engine::Loan& loan, const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& progress) {
    const unsigned long long card = gpumon::mainAdapterMemory();
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    const bool ownCard = card > 3ull * 1000 * 1000 * 1000;
    if (!(ownCard && card < 22ull * 1000 * 1000 * 1000) && !(!ownCard && ms.ullAvailPhys < 14ull * 1000 * 1000 * 1000)) return true;
    progress("making room: the chat model is unloaded for a moment");
    return Engine::get().lend(loan, cancel);
}
std::mutex g_testMutex;
images::Test g_test;
std::thread g_testThread;
std::atomic<bool> g_testCancel{false};
}  // namespace

namespace images {

std::string modelFile() {
    const std::string s = Settings::get().str("image_model");
    return Engine::modelPath(s.empty() ? "SD\\sd_xl_base_1.0.safetensors" : s);
}
std::vector<std::string> models() {
    std::vector<std::string> files, out;
    sys::listFiles(Engine::modelPath("SD"), files, 2);
    for (auto& f : files) {
        const std::string l = sys::lower(f);
        if (l.find("vae") != std::string::npos) continue;
        if ((l.size() > 12 && l.rfind(".safetensors") == l.size() - 12) || (l.size() > 5 && (l.rfind(".ckpt") == l.size() - 5 || l.rfind(".gguf") == l.size() - 5)))
            out.push_back("SD/" + f);
    }
    std::sort(out.begin(), out.end());
    return out;
}
std::string vaeFile() {
    const std::string s = Settings::get().str("image_vae");
    if (!s.empty()) return Engine::modelPath(s);
    // the default VAE belongs to SDXL checkpoints: it repairs their half-precision output
    const std::string d = Engine::modelPath("SD\\sdxl_vae.safetensors");
    return sys::exists(d) ? d : "";
}
bool internalReady(std::string* why) {
    if (Settings::get().str("image_internal") == "off") {
        if (why) *why = "the built-in generator is switched off: Settings > Images";
        return false;
    }
    const bool engine = sys::exists(sdExe("vulkan")) || sys::exists(sdExe("cpu")) || sys::exists(sdExe("cuda"));
    const bool model = sys::exists(modelFile()) && !sys::isDir(modelFile());
    if (why) *why = !engine ? "the image engine is not downloaded yet: Settings > Images" : !model ? "there is no image model yet: Settings > Images" : "";
    return engine && model;
}
bool bakeryReady() {
    const std::string p = Settings::get().str("bakery_path");
    return !p.empty() && sys::exists(p) && !sys::isDir(p);
}
std::string toolLabel(const std::string& tool) {
    if (tool == "bakery") return "Bakery (Krea 2)";
    return "Built-in (" + sys::fileName(modelFile()) + ")";
}

void forgetStoppedBakery() {
    std::string exe;
    if (!sys::readFile(bakeryFlag(), exe)) return;
    removeBakeryMark(sys::trim(exe));
    sys::removeFile(bakeryFlag());
}

// ---------------- what the user asked for in so many words: a size, what to leave out, words to put in front
namespace {
// "no door knobs, without weapons." -> "door knobs, weapons": a negative prompt lists the things themselves
std::string tidyAvoid(const std::string& s) {
    std::string out, item;
    auto flush = [&] {
        std::string t = sys::trim(item);
        item.clear();
        for (bool again = true; again;) {
            again = false;
            for (const char* w : {"and ", "no ", "not ", "without "})
                if (sys::lower(t.substr(0, strlen(w))) == w) { t = sys::trim(t.substr(strlen(w))); again = true; }
        }
        while (!t.empty() && (t.back() == '.' || t.back() == '!')) t.pop_back();
        if (!t.empty()) out += (out.empty() ? "" : ", ") + t;
    };
    for (char c : s) if (c == ',' || c == ';' || c == '\n') flush(); else item += c;
    flush();
    return out;
}
// what is left after cutting pieces out: no doubled or hanging commas and blanks
std::string tidyRest(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (isspace((unsigned char)c)) { if (!o.empty() && o.back() != ' ') o += ' '; continue; }
        if (c == ',' || c == ';') {
            while (!o.empty() && o.back() == ' ') o.pop_back();
            if (o.empty() || o.back() == ',' || o.back() == ';') continue;
        }
        o += c;
    }
    while (!o.empty() && (o.back() == ' ' || o.back() == ',' || o.back() == ';')) o.pop_back();
    return o;
}
}

Wishes wishes(const std::string& text) {
    Wishes w;
    const std::string low = sys::lower(text);          // ASCII only changes, so positions stay the same
    std::vector<std::pair<size_t, size_t>> cut;        // pieces taken out of the description
    auto letter = [&](size_t i) { return i < low.size() && isalnum((unsigned char)low[i]); };

    // sizes: "320x320", "320 by 320", "size 1920 x 1080 px"
    for (size_t i = 0; i < low.size();) {
        if (!isdigit((unsigned char)low[i]) || (i && (letter(i - 1) || low[i - 1] == '.'))) { i++; continue; }
        size_t p = i;
        auto number = [&](int& v) { size_t d = 0; v = 0; while (p < low.size() && isdigit((unsigned char)low[p]) && d < 6) { v = v * 10 + (low[p] - '0'); p++; d++; } return d > 0 && d < 6; };
        auto blanks = [&] { while (p < low.size() && low[p] == ' ') p++; };
        auto word = [&](const char* s) { if (low.compare(p, strlen(s), s) != 0) return false; p += strlen(s); return true; };
        int a = 0, b = 0;
        if (!number(a)) { i = p + 1; continue; }
        blanks(); word("px"); blanks();
        if (!(word("x") || word("\xc3\x97") || word("*") || word("by "))) { i = std::max(p, i + 1); continue; }
        blanks();
        if (!number(b)) { i = std::max(p, i + 1); continue; }
        size_t end = p;
        blanks();
        const bool unit = word("pixels") || word("pixel") || word("px");
        if (unit) end = p;
        // a lead such as "size", "resolution:" or "dimensions of"
        size_t from = i;
        bool lead = false;
        for (const char* s : {"image size", "picture size", "size", "resolution", "dimensions"}) {
            size_t q = i;
            while (q && (low[q - 1] == ' ' || low[q - 1] == ':' || low[q - 1] == '=')) q--;
            if (q >= 3 && low.compare(q - 3, 3, " of") == 0) q -= 3;
            const size_t n = strlen(s);
            if (q >= n && low.compare(q - n, n, s) == 0 && (q == n || !letter(q - n - 1))) { from = q - n; lead = true; break; }
        }
        if (a >= 16 && b >= 16 && a <= 4096 && b <= 4096 && !letter(end) && (lead || unit || (a >= 64 && b >= 64))) {
            w.sizes++; w.width = a; w.height = b;
            cut.push_back({from, end});
        }
        i = end;
    }

    // "negative prompt: ...", "pre prompt: ..." up to the line's end, a semicolon, the other label or a size
    struct Label { size_t at, text; bool negative; };
    std::vector<Label> labels;
    for (auto& l : {std::pair<const char*, bool>{"negative prompt", true}, {"negative-prompt", true}, {"negative", true},
                    {"pre prompt", false}, {"pre-prompt", false}, {"preprompt", false}, {"pre_prompt", false}}) {
        for (size_t at = low.find(l.first); at != std::string::npos; at = low.find(l.first, at + 1)) {
            if (at && letter(at - 1)) continue;
            size_t p = at + strlen(l.first);
            while (p < low.size() && low[p] == ' ') p++;
            if (p >= low.size() || (low[p] != ':' && low[p] != '=')) continue;
            labels.push_back({at, p + 1, l.second});
        }
    }
    for (auto& l : labels) {
        size_t end = low.size();
        for (char stop : {'\n', ';'}) end = std::min(end, low.find(stop, l.text) == std::string::npos ? low.size() : low.find(stop, l.text));
        for (auto& other : labels) if (other.at >= l.text) end = std::min(end, other.at);
        for (auto& c : cut) if (c.first >= l.text) end = std::min(end, c.first);
        const std::string value = text.substr(l.text, end - l.text);
        if (l.negative) { const std::string t = tidyAvoid(value); if (!t.empty()) w.avoid += (w.avoid.empty() ? "" : ", ") + t; }
        else w.pre = tidyRest(value);
        cut.push_back({l.at, end});
    }

    std::sort(cut.begin(), cut.end());
    std::string rest;
    size_t done = 0;
    for (auto& c : cut) {
        if (c.first > done) rest += text.substr(done, c.first - done) + " ";
        done = std::max(done, c.second);
    }
    if (done < text.size()) rest += text.substr(done);
    w.rest = tidyRest(rest);
    return w;
}

std::string avoidList(const std::string& asked) { return tidyAvoid(asked); }

// The size to generate at for an asked size: the same shape (up to 3 : 1), about a million pixels or more, in steps
// the generators accept. The result is then cut and scaled to exactly the asked size.
void generationSize(int width, int height, int& gw, int& gh) {
    const double ratio = std::max(1.0 / 3, std::min(3.0, (double)width / height));
    const double area = std::max(1024.0 * 1024.0, std::min(1536.0 * 1536.0, (double)width * height));
    gw = std::max(64, (int)std::lround(std::sqrt(area * ratio) / 64) * 64);
    gh = std::max(64, (int)std::lround(std::sqrt(area / ratio) / 64) * 64);
}

Result generate(const Request& r, const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& progress) {
    std::unique_lock<std::mutex> one(g_one, std::try_to_lock);
    while (!one.owns_lock()) {
        if (cancel) { Result x; x.error = "stopped"; return x; }
        progress("waiting for another picture to finish");
        Sleep(300);
        (void)one.try_lock();
    }
    Engine::Loan loan;
    if (!makeRoom(loan, cancel, progress)) { Result x; x.error = "stopped"; return x; }
    Request q = r;
    if (!q.pre.empty()) q.prompt = q.pre + ", " + q.prompt;
    if (q.width > 0 || q.height > 0) {
        q.width = std::max(16, std::min(4096, q.width > 0 ? q.width : q.height));
        q.height = std::max(16, std::min(4096, q.height > 0 ? q.height : q.width));
        generationSize(q.width, q.height, q.genWidth, q.genHeight);
    }
    Result x = q.tool == "bakery" ? runBakery(q, cancel, progress) : runInternal(q, cancel, progress);
    if (x.ok && q.width > 0) {                        // exactly the asked size
        const std::string made = q.output + ".made.png";
        int w = 0, h = 0;
        if (!MoveFileExW(sys::widen(q.output).c_str(), sys::widen(made).c_str(), MOVEFILE_REPLACE_EXISTING) ||
            !pictureTo(made, w, h, q.output, q.width, q.height)) { x.ok = false; x.error = "the picture cannot be brought to the asked size"; }
        else { x.width = q.width; x.height = q.height; }
        sys::removeFile(made);
    }
    return x;
}

std::string quoteArg(const std::string& s) { return quote(s); }

// Runs another program that writes one result file, with a log, its graphics use and its progress lines.
ToolRun runTool(const std::string& exe, const std::string& args, const std::string& tag, const std::string& label, const std::string& expected,
                const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& progress, bool needsMemory) {
    ToolRun res;
    std::unique_lock<std::mutex> one(g_one, std::try_to_lock);
    while (!one.owns_lock()) {
        if (cancel) { res.error = "stopped"; return res; }
        progress("waiting for another job to finish");
        Sleep(300);
        (void)one.try_lock();
    }
    Engine::Loan loan;
    if (needsMemory && !makeRoom(loan, cancel, progress)) { res.error = "stopped"; return res; }
    res.logFile = newLog(tag);
    append(res.logFile, header("Dopplers LLM Play - " + label) + "program: " + exe + "\ncommand: " + args + "\n\n--- output:\n");
    sys::removeFile(expected);
    std::string tail;
    GpuWatch gpu;
    unsigned long code = 1;
    const double t0 = sys::now();
    std::string status = label + " is working";
    double told = 0;
    progress(status);
    std::atomic<bool> finished{false};
    std::thread clock([&] {                          // some programs say nothing for minutes: show the time passing
        while (!finished) {
            Sleep(500);
            if (sys::now() - told < 2) continue;
            told = sys::now();
            std::string s;
            { std::lock_guard<std::mutex> g(g_statusMutex); s = status; }
            progress(s + ", " + std::to_string((int)(sys::now() - t0)) + " s");
        }
    });
    const bool started = runWatched(exe, args, exe.substr(0, exe.find_last_of("\\/")), cancel, [&](const std::string& chunk) {
        append(res.logFile, chunk);
        tail += chunk;
        if (tail.size() > 20000) tail.erase(0, tail.size() - 10000);
        const size_t k = tail.rfind('[');            // Bakery: "\r[ 42%] status"
        if (k != std::string::npos && tail.find("%]", k) != std::string::npos && tail.find("%]", k) - k < 6) {
            const size_t e = tail.find_first_of("\r\n", k);
            std::lock_guard<std::mutex> g(g_statusMutex);
            status = label + " " + sys::trim(sys::toUtf8(tail.substr(k, e == std::string::npos ? e : e - k)));
        }
    }, gpu, code);
    finished = true;
    clock.join();
    res.seconds = sys::now() - t0;
    append(res.logFile, "\n\n--- exit code " + std::to_string(code) + " after " + std::to_string((int)res.seconds) + " s\n--- graphics use:\n" + gpu.summary() + gpu.timeline());
    if (cancel) { res.error = "stopped"; return res; }
    if (started && code == 0 && sys::fileSize(expected) > 100) { res.ok = true; return res; }
    const std::string p = problem(tail);
    res.error = label + " could not make the file" + (p.empty() ? std::string() : ": " + sys::toUtf8(p)) + " (log: " + sys::fileName(res.logFile) + ")";
    sys::log(res.error);
    return res;
}

bool startTest(std::string& err) {
    std::lock_guard<std::mutex> g(g_testMutex);
    if (g_test.running) { err = "a test is already running"; return false; }
    if (!internalReady(&err)) return false;
    if (g_testThread.joinable()) g_testThread.join();
    g_test = Test(); g_test.running = true; g_test.stage = "starting";
    g_testCancel = false;
    g_testThread = std::thread([] {
        Request r;
        r.tool = "internal"; r.prompt = "a red apple on a wooden table, soft window light, sharp focus"; r.avoid = "text";
        r.output = sys::join(sys::dataDir(), "logs\\image-test.png");
        const Result x = generate(r, g_testCancel, [](const std::string& s) { std::lock_guard<std::mutex> g2(g_testMutex); g_test.stage = s; });
        std::lock_guard<std::mutex> g2(g_testMutex);
        g_test.running = false; g_test.ok = x.ok;
        char b[200];
        snprintf(b, sizeof b, " %d x %d in %.0f s on %s.", x.width, x.height, x.seconds, x.backend.c_str());
        g_test.result = x.ok ? x.model + " made a picture:" + b + (x.gpuNote.empty() ? "" : " " + x.gpuNote) + " Saved as " + r.output : x.error;
    });
    return true;
}
void stopTest() {
    g_testCancel = true;
    std::thread t;
    { std::lock_guard<std::mutex> g(g_testMutex); t = std::move(g_testThread); }
    if (t.joinable()) t.join();
}
Test testState() { std::lock_guard<std::mutex> g(g_testMutex); return g_test; }

}  // namespace images
