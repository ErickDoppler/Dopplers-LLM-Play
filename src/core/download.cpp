#include "core/download.h"
#include "util/sys.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <cstdio>

unsigned long long Pack::bytes() const { unsigned long long n = 0; for (auto& f : files) n += f.size; return n; }

int cudaDriverMajor() {
    static const int major = [] {
        HMODULE h = LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!h) return 0;
        using Init = int(__stdcall*)(unsigned);
        using Ver = int(__stdcall*)(int*);
        auto init = (Init)(void*)GetProcAddress(h, "cuInit");
        auto ver = (Ver)(void*)GetProcAddress(h, "cuDriverGetVersion");
        int v = 0;
        if (!init || !ver || init(0) != 0 || ver(&v) != 0) v = 0;
        FreeLibrary(h);
        return v / 1000 * 100 + (v % 1000) / 10;   // 13050 -> 1305
    }();
    return major;
}

std::vector<Pack> catalog() {
    const std::string hf = "https://huggingface.co/ggml-org/Inkling-2-Mini-GGUF/resolve/main/";
    const std::string strata = "https://github.com/Niko1221/Strata/releases/download/";
    std::vector<Pack> v;
    const int cuda = cudaDriverMajor();
// Qwen4-35B-A3B runs on STRATA's engine, which needs an NVIDIA driver with CUDA 13 (580.65 or newer).
    if (cuda >= 1300) {
        Pack e; e.id = "strata"; e.label = "Engine for Qwen4"; e.zip = true; e.card = 1;
        e.note = "STRATA (github.com/Niko1221/Strata, MIT), release v0.2.28. Needs NVIDIA driver 580.65 or newer.";
        e.files = {{"https://github.com/Niko1221/Strata/releases/download/v0.2.28/strata-q4-lite-0.1.76-windows-x86_64-cuda-cuda13.tar.gz",
                    "strata-engine.tar.gz", 694722327ull, "df4486570b63dc66cbb3a29b83451cfe9e466b2e4e48a00359db33dafcdaa59a", "strata\\engine"}};
        e.proof = {"strata\\engine\\strata-q4-lite.exe", "strata\\engine\\strata-vision.exe", "strata\\engine\\cublas64_13.dll"};
        v.push_back(e);

        const std::string q = "https://huggingface.co/SC117/Qwen4-35B-A3B-abliterated-Strata/resolve/25335dffae6c2ea3f8bb849a7db307eb6be3a6ee/";
        auto file = [&](const char* name, unsigned long long size, const char* sha) {
            std::string local = std::string("Qwen4\\") + name;
            for (auto& c : local) if (c == '/') c = '\\';
            return PackFile{q + name, local, size, sha};
        };
        Pack s; s.id = "qwen4"; s.label = "Qwen4 shared files"; s.card = 1;
        s.note = "Lookup table, draft file, picture reader and tokenizer: needed once, for any Qwen4 size below.";
        s.files = {file("tokenizer/tokenizer.json", 13305274ull, "acfb8b5f1aefe5b6705cb33f4bd82e0525efcd6c26658f26a15397696983262e"),
                   file("Qwen4-35B-A3B-PLE-Q8_0.gguf", 21760423792ull, "d40e5a44c5859d1a9c215c219feb1108d212898f8f3b74565703e3147d7bbf56"),
                   file("Qwen4-35B-A3B-MTP.strata", 375226368ull, "a88c15d27b271bb379ff03755c49bea761d5c17ec55ddb0b3ef36e1a3eebcbc2"),
                   file("Qwen4-35B-A3B-Vision.strata", 893190144ull, "950cf1924f70cc7022d77a8608e2530441c877c4668095571392ded39f2005b0")};
        v.push_back(s);

        auto size = [&](const char* id, const char* label, const char* what, const char* name, unsigned long long bytes, const char* sha, int card) {
            Pack p; p.id = id; p.label = label; p.card = card;
            p.note = std::string(what) + " Uncensored: a third-party build by SC117 with the model's refusals removed. It also follows "
                     "harmful requests. Not made or checked by Qwen or by this app. Needs about 64 GB of memory.";
            p.files = {file(name, bytes, sha)};
            p.needs = {"strata", "qwen4"};
            v.push_back(p);
        };
        size("qwen4-compact", "Qwen4-35B-A3B Compact (fastest)", "The smallest and least accurate; most of it fits on a 12 GB card.",
             "Qwen4-35B-A3B-Compact-abliterated.strata", 11489329152ull, "38360e9a979b538e88f13b9225b635a2db817d5f8a2db7a6fbdb3d6922cb4e3b", 1);
        size("qwen4-balanced", "Qwen4-35B-A3B Balanced", "Nearly as accurate as the full model, about a third of Compact's speed on 12 GB.",
             "Qwen4-35B-A3B-Balanced-abliterated.strata", 22636199936ull, "36d6f96974e0ac008a70b156fec4af4107b58d5467d872cc75039152c13fef01", 2);
        size("qwen4-ultra", "Qwen4-35B-A3B Ultra (most accurate)", "The largest, for cards with much video memory.",
             "Qwen4-35B-A3B-Ultra-abliterated.strata", 28078309376ull, "884b493fd949ef5dd7c0a5011e2fc4178e144af1c70ee6541f7716ad2be95cb0", 3);
    }
    // STRATA's engines run on NVIDIA graphics cards: the current build needs a driver with CUDA 13, an older one CUDA 12.
    if (cuda >= 1200) {
        Pack p; p.id = "engine"; p.label = "Engine for Inkling-2-Mini"; p.zip = true; p.card = 1;
        p.note = "STRATA (github.com/Niko1221/Strata, MIT), release v0.2.25. Needs an NVIDIA RTX card.";
        if (cuda >= 1300) {
            p.files = {{strata + "v0.2.25/strata-inkling-0.1.73-windows-x86_64-cuda-cuda13.tar.gz", "strata-inkling.tar.gz", 445987319ull,
                        "e60431ab33d5bdb13f2380392cd8412097e3ba80a3aca1aaae61acb1e4db9b8e", "strata\\inkling"}};
            p.proof = {"strata\\inkling\\strata-inkling.exe", "strata\\inkling\\cublas64_13.dll"};
        } else {
            p.files = {{strata + "v0.2.25/strata-inkling-0.1.73-windows-x86_64-cuda-cuda12.tar.gz", "strata-inkling.tar.gz", 640701055ull,
                        "239e74bf821e579799da8c64b2677fec7a8b88d6e2c41873e0e6de6ccfab59c7", "strata\\inkling"}};
            p.proof = {"strata\\inkling\\strata-inkling.exe", "strata\\inkling\\cublas64_12.dll"};
        }
        v.push_back(p);
    }
    {
        Pack p; p.id = "model"; p.label = "Inkling-2-Mini (language model)"; p.card = 1; p.needs = {"engine"};
        p.note = "Thinking Machines Lab, Apache-2.0. Needs about 24 GB of free memory.";
        p.files = {{hf + "Inkling-2-Mini-IQ4_NL.gguf", "Inkling-2-Mini-IQ4_NL.gguf", 17627940768ull,
                    "cbdf3fa9dc50a4124977980f37da4f1fa764b0cfe800d275cd43d26ce2a81af4"}};
        v.push_back(p);
    }
    {
        Pack p; p.id = "vision"; p.label = "Inkling-2-Mini image input"; p.card = 1;
        p.note = "Lets Inkling look at pictures, for every Inkling build below.";
        p.files = {{"https://huggingface.co/SC117/Inkling-2-Mini-abliterated-Strata/resolve/ae324ac3676b97a3f67b475ffc2534c7521ff7c4/Inkling-2-Mini-Vision.strata",
                    "Inkling-2-Mini-Vision.strata", 636526592ull, "6589eff47f9c20bc3a032faa3d449f10bf4f04a84cc6b2ee8a44d51d2b6fc677"}};
        v.push_back(p);
    }
    // Third-party builds of the same model with its refusals removed. Fixed revisions, so the checksums stay right.
    auto variant = [&](const char* id, const char* label, const char* by, const char* repo, const char* revision,
                       const char* file, unsigned long long size, const char* sha) {
        Pack p; p.id = id; p.label = label;
        p.note = std::string("Uncensored: a third-party build by ") + by + " with the model's refusals removed. It also follows harmful "
                 "requests. Not made or checked by Thinking Machines Lab or by this app. Optional.";
        p.files = {{std::string("https://huggingface.co/") + repo + "/resolve/" + revision + "/" + file, file, size, sha}};
        p.needs = {"engine"};
        v.push_back(p);
    };
    variant("model-abiray", "Inkling-2-Mini Uncensored, Abiray (IQ4_NL)", "Abiray (from OpenUncensored)", "Abiray/Inkling-2-Mini-Uncensored-GGUF",
            "4f86d37974746901ab40a9a34bcd309ca64a4c83", "Inkling-2-Mini-Uncensored-IQ4_NL.gguf", 14922756096ull,
            "e6680ab9f97c4aadee065273ec063124d543c66708c0a7d64849c424c3dbdace");
    variant("model-atomic", "Inkling-2-Mini Uncensored, AtomicChat (Q4_K)", "AtomicChat", "AtomicChat/Inkling-2-Mini-Uncensored-GGUF",
            "08c8d66f208fc48bb0d801cd5374e38fc691cfd3", "Inkling-2-Mini-Uncensored-AD-Q4_K.gguf", 16525559776ull,
            "36e99f1f56ca33cb356f19d7e3822938f65af1cde978ad13170238928d4c955f");
    variant("model-unbound", "Inkling-2-Mini Unbound v3.1, nokeepai (Q4_K_M)", "nokeepai", "nokeepai/Inkling-2-Mini-Unbound-GGUF",
            "6b0dba38f61bee699689542ec2a9a82750f04341", "Inkling-2-Mini-Unbound-v3.1-Q4_K_M.gguf", 17782517280ull,
            "8234fa1ac69423f6370e4d32684b103b56286bb9ade33cdfd73fea1475ff99df");

    const std::string sd = "https://github.com/leejet/stable-diffusion.cpp/releases/download/master-1158-b3319c0/";
    {
        Pack p; p.id = "sd";p.label = "Image engine (CPU and Vulkan)"; p.zip = true;
        p.note = "stable-diffusion.cpp: pictures on NVIDIA, AMD and Intel graphics or on the processor.";
        p.files = {{sd + "sd-master-b3319c0-bin-win-cpu-x64.zip", "sd-cpu.zip", 19139978ull, "100ddf7399cdd90df16b1d257ff71febaad041583c05df673f6234c52994e74d", "sd\\cpu"},
                   {sd + "sd-master-b3319c0-bin-win-vulkan-x64.zip", "sd-vulkan.zip", 31162099ull, "aff51913e94a2b3165fd058660a61fabc882333e57d811154e50ab67bb439555", "sd\\vulkan"}};
        p.proof = {"sd\\cpu\\sd-cli.exe", "sd\\vulkan\\sd-cli.exe"};
        v.push_back(p);
    }
    if (cuda >= 1200) {
        Pack p; p.id = "sd-cuda"; p.label = "Image engine for CUDA (NVIDIA)"; p.zip = true; p.card = 1;
        p.note = "Faster pictures on NVIDIA graphics cards.";
        p.files = {{sd + "sd-master-b3319c0-bin-win-cuda12-x64.zip", "sd-cuda.zip", 428091520ull, "46cb539d4539dcf8981f60a194853c8b7c547675b8808d1e69aab5787f9d81d1", "sd\\cuda"},
                   {sd + "cudart-sd-bin-win-cu12-x64.zip", "sd-cudart.zip", 563452046ull, "fe20366827d357c00797eebb58244dddab7fd9a348d70090c3871004c320f38d", "sd\\cuda"}};
        p.proof = {"sd\\cuda\\sd-cli.exe", "sd\\cuda\\cudart64_12.dll"};
        v.push_back(p);
    }
    {
        Pack p; p.id = "sdxl"; p.label = "Stable Diffusion XL Base 1.0 and its fixed VAE"; p.card = 1;
        p.note = "Image model by Stability AI (CreativeML Open RAIL++-M licence); VAE by madebyollin (MIT).";
        p.files = {{"https://huggingface.co/stabilityai/stable-diffusion-xl-base-1.0/resolve/main/sd_xl_base_1.0.safetensors", "SD\\sd_xl_base_1.0.safetensors",
                    6938078334ull, "31e35c80fc4829d14f90153f4c74cd59c90b779f6afe05a74cd6120b893f7e5b"},
                   {"https://huggingface.co/madebyollin/sdxl-vae-fp16-fix/resolve/main/sdxl_vae.safetensors", "SD\\sdxl_vae.safetensors",
                    334641162ull, "235745af8d86bf4a4c1b5b4f529868b37019a10f7c0b2e79ad0abca3a22bc6e1"}};
        v.push_back(p);
    }
    {
        Pack p; p.id = "voice-engine"; p.label = "Voice input: speech engine (runs on the processor)"; p.zip = true; p.card = 1;
        p.note = "whisper.cpp by ggml-org (MIT licence). Needed with the speech model below.";
        p.files = {{"https://github.com/ggml-org/whisper.cpp/releases/download/b5907/whisper-bin-x64.zip", "whisper-bin-x64.zip", 9168428ull,
                    "ecca07b277d943e9b9f4712856a144b857271a6b333104e511e1988e80db582b", "whisper"}};
        p.proof = {"whisper\\whisper-cli.exe"};
        v.push_back(p);
    }
    {
        Pack p; p.id = "voice-model"; p.label = "Voice input: speech model for English, Ukrainian and many more (Whisper large-v3-turbo)"; p.card = 1;
        p.note = "Speech recognition model by OpenAI (MIT licence), in ggml-org's smaller form. Many languages.";
        p.files = {{"https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/ggml-large-v3-turbo-q5_0.bin",
                    "whisper\\ggml-large-v3-turbo-q5_0.bin", 574041195ull, "394221709cd5ad1f40c46e6031ca61bce88931e6e088c188294c6d5a55ffa7e2"}};
        p.needs = {"voice-engine"};
        v.push_back(p);
    }
    {
        Pack p; p.id = "voice-uk"; p.label = "Spoken answers: Ukrainian voice with emotions"; p.card = 1;
        p.note = "liltts by skypro1111 (code Apache-2.0, voice MIT) with ONNX Runtime Web by Microsoft (MIT). Two voices, "
                 "runs on the processor. A small new project: it can misread rare words and names.";
        const std::string ort = "https://cdn.jsdelivr.net/npm/onnxruntime-web@1.20.1/dist/";
        const std::string hf = "https://huggingface.co/skypro1111/liltts/resolve/ce549561227aea2e02ec9eb8b529867eaeb909fc/";
        p.files = {{ort + "ort.wasm.min.js", "liltts\\ort.wasm.min.js", 49026ull, "e66568724f8848e57cc2a56e4bea3a5b86ce3ff81b2da11eac8ed7ab02b27bd4"},
                   {ort + "ort-wasm-simd-threaded.mjs", "liltts\\ort-wasm-simd-threaded.mjs", 24618ull, "745eb7c0ce6f18a6aa521971b2877babc7ffb27eecb58ab3bc6e5ef4692672e8"},
                   {ort + "ort-wasm-simd-threaded.wasm", "liltts\\ort-wasm-simd-threaded.wasm", 11246032ull, "207d02be4591c156b0a98f024f3d58005b5b04c92274d759fb390338c63559ea"},
                   {"https://raw.githubusercontent.com/skypro1111/liltts/679f22ac48225be2fbe63679fedc787069eddf68/web/uk-frontend.js",
                    "liltts\\uk-frontend.js", 48972ull, "10c9b5427fb7b9402e82b98424de54bc2b8322ca1dbe3a8730290fcb4267b3a9"},
                   {hf + "onnx/model.onnx", "liltts\\model.onnx", 73881244ull, "3d9bee19a763b4570ff97a60679fa3939d8b91e95bd2763a12da9b0248d630f8"},
                   {hf + "web/stress.bin.gz", "liltts\\stress.bin.gz", 5360957ull, "49c4f452e063183c12859caf546d447ddd9268a83146a974c0f2205858cd3e39"}};
        v.push_back(p);
    }
    {
        // trained for this app (trainer\), published as a release of liltts-english; the runtime files are the Ukrainian voice's
        Pack p; p.id = "voice-en"; p.label = "Spoken answers: English voice"; p.card = 1;
        p.note = "A liltts voice trained on speech made with Kokoro-82M (Apache-2.0), four women and two men, with ONNX Runtime Web "
                 "by Microsoft (MIT). Runs on the processor.";
        const std::string ort = "https://cdn.jsdelivr.net/npm/onnxruntime-web@1.20.1/dist/";
        const std::string en = "https://github.com/ErickDoppler/liltts-english/releases/download/v2.0/english-v2-";
        p.files = {{ort + "ort.wasm.min.js", "liltts\\ort.wasm.min.js", 49026ull, "e66568724f8848e57cc2a56e4bea3a5b86ce3ff81b2da11eac8ed7ab02b27bd4"},
                   {ort + "ort-wasm-simd-threaded.mjs", "liltts\\ort-wasm-simd-threaded.mjs", 24618ull, "745eb7c0ce6f18a6aa521971b2877babc7ffb27eecb58ab3bc6e5ef4692672e8"},
                   {ort + "ort-wasm-simd-threaded.wasm", "liltts\\ort-wasm-simd-threaded.wasm", 11246032ull, "207d02be4591c156b0a98f024f3d58005b5b04c92274d759fb390338c63559ea"},
                   {en + "model.onnx", "liltts-en\\model.onnx", 96134051ull, "87c6080fdfbac3c7aafb66bd4c270866e3813f8bdf43401747385f389fb9069d"},
                   {en + "voice.json", "liltts-en\\voice.json", 1315ull, "c5141ab0670905910138bbf822dd90ed6ba33fb1ddda0dc0136b8324f2dfbf38"},
                   {en + "cmudict.dict.gz", "liltts-en\\cmudict.dict.gz", 915076ull, "8267bf3410b37caaf44748dd27110dd7cdb36d42a01ac0dd64193bb7a4ae7c41"},
                   {en + "NOTICE.txt", "liltts-en\\NOTICE.txt", 2621ull, "e9932ad7a9deae08e89346f71d605b187295229deb9dc957a23e75d3e95a95ca"}};
        v.push_back(p);
    }
    {
        // the three runtime files are the Ukrainian voice's too: they are fetched once
        Pack p; p.id = "voice-filter"; p.label = "Voice input: speech detector (ignores barking and other noise)"; p.card = 1;
        p.note = "Silero VAD by the Silero team (MIT) with ONNX Runtime Web by Microsoft (MIT). Runs on the processor.";
        const std::string ort = "https://cdn.jsdelivr.net/npm/onnxruntime-web@1.20.1/dist/";
        p.files = {{ort + "ort.wasm.min.js", "liltts\\ort.wasm.min.js", 49026ull, "e66568724f8848e57cc2a56e4bea3a5b86ce3ff81b2da11eac8ed7ab02b27bd4"},
                   {ort + "ort-wasm-simd-threaded.mjs", "liltts\\ort-wasm-simd-threaded.mjs", 24618ull, "745eb7c0ce6f18a6aa521971b2877babc7ffb27eecb58ab3bc6e5ef4692672e8"},
                   {ort + "ort-wasm-simd-threaded.wasm", "liltts\\ort-wasm-simd-threaded.wasm", 11246032ull, "207d02be4591c156b0a98f024f3d58005b5b04c92274d759fb390338c63559ea"},
                   {"https://raw.githubusercontent.com/snakers4/silero-vad/v5.1.2/src/silero_vad/data/silero_vad.onnx",
                    "vad\\silero_vad.onnx", 2327524ull, "2623a2953f6ff3d2c1e61740c6cdb7168133479b267dfef114a4a3cc5bdd788f"}};
        v.push_back(p);
    }
    return v;
}

bool packInstalled(const Pack& p) {
    if (p.zip) {
        for (auto& f : p.proof) if (!sys::exists(sys::join(sys::dataDir(), f))) return false;
        return true;
    }
    for (auto& f : p.files) if (sys::fileSize(sys::join(sys::modelDir(), f.name)) != f.size) return false;
    return true;
}

namespace {
struct Handle { HINTERNET h = nullptr; ~Handle() { if (h) WinHttpCloseHandle(h); } };

class Sha256 {
public:
    Sha256() {
        ok_ = BCryptOpenAlgorithmProvider(&alg_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
              BCryptCreateHash(alg_, &h_, nullptr, 0, nullptr, 0, 0) == 0;
    }
    ~Sha256() { if (h_) BCryptDestroyHash(h_); if (alg_) BCryptCloseAlgorithmProvider(alg_, 0); }
    void add(const void* p, size_t n) { if (ok_) ok_ = BCryptHashData(h_, (PUCHAR)p, (ULONG)n, 0) == 0; }
    std::string hex() {
        unsigned char d[32];
        if (!ok_ || BCryptFinishHash(h_, d, 32, 0) != 0) return "";
        std::string s; char b[3];
        for (unsigned char c : d) { snprintf(b, sizeof b, "%02x", c); s += b; }
        return s;
    }
private:
    BCRYPT_ALG_HANDLE alg_ = nullptr; BCRYPT_HASH_HANDLE h_ = nullptr; bool ok_ = false;
};

}  // namespace

Downloader& Downloader::get() { static Downloader d; return d; }
Downloader::~Downloader() { cancel_ = true; if (th_.joinable()) th_.join(); }

bool Downloader::start(const std::vector<std::string>& ids, std::string& err) {
    std::lock_guard<std::mutex> g(m_);
    if (running_) { err = "a download is already running"; return false; }
    std::vector<Pack> todo;
    unsigned long long need = 0;
    const std::vector<Pack> all = catalog();
    std::vector<std::string> wanted = ids;
    for (auto& p : all)                      // what the chosen ones cannot work without
        for (auto& id : ids) if (p.id == id) wanted.insert(wanted.end(), p.needs.begin(), p.needs.end());
    for (auto& p : all)                      // in the list's order: engine and shared files before a model
        for (auto& id : wanted)
            if (p.id == id && !packInstalled(p)) { todo.push_back(p); need += p.bytes() * (p.zip ? 3 : 1); break; }
    if (todo.empty()) { err = "nothing to download: the selected parts are already there"; return false; }
    sys::makeDirs(sys::modelDir()); sys::makeDirs(sys::dataDir());
    ULARGE_INTEGER freeBytes = {};
    if (GetDiskFreeSpaceExW(sys::widen(sys::exeDir()).c_str(), &freeBytes, nullptr, nullptr) && freeBytes.QuadPart < need + 500000000ull) {
        err = "not enough disk space: about " + sys::humanSize(need) + " needed, " + sys::humanSize(freeBytes.QuadPart) + " free"; return false;
    }
    if (th_.joinable()) th_.join();
    cancel_ = false; have_ = 0; total_ = 0; speed_ = 0; speedAt_ = sys::now(); speedHave_ = 0;
    for (auto& p : todo) total_ += p.bytes();
    st_ = DownloadState(); st_.running = true; running_ = true;
    th_ = std::thread([this, todo] { run(todo); });
    return true;
}

DownloadState Downloader::state() {
    std::lock_guard<std::mutex> g(m_);
    DownloadState s = st_;
    s.have = have_; s.total = total_;
    double t = sys::now();
    if (s.running && t - speedAt_ >= 1.0) {
        speed_ = have_ >= speedHave_ ? (double)(have_ - speedHave_) / (t - speedAt_) : 0;
        speedAt_ = t; speedHave_ = have_;
    }
    s.bytesPerSecond = s.running ? speed_ : 0;
    return s;
}

void Downloader::run(std::vector<Pack> packs) {
    std::string err;
    const std::string work = sys::join(sys::dataDir(), "download");
    auto phase = [&](const std::string& p, const std::string& f) { std::lock_guard<std::mutex> g(m_); st_.phase = p; st_.file = f; };
    bool ok = true;
    for (auto& p : packs) {
        if (!ok) break;
        std::vector<std::string> zips;
        for (auto& f : p.files) {
            const std::string dest = sys::join(p.zip ? work : sys::modelDir(), f.name);
            if (sys::exists(dest) && sys::fileSize(dest) == f.size) { have_ += f.size; }
            else {
                phase("Downloading", f.name);
                const unsigned long long before = have_;
                ok = false;
                for (int attempt = 0; attempt < 5 && !ok && !cancel_; attempt++) {
                    if (attempt) Sleep(2000);
                    have_ = before;                          // the partial file is counted again on resume
                    ok = fetch(f, dest, err);
                }
                if (!ok) { err = f.name + ": " + (cancel_ ? "cancelled" : err); break; }
            }
            zips.push_back(dest);
        }
        if (ok && p.zip) {
            phase("Installing", p.label);
            for (size_t z = 0; ok && z < zips.size(); z++) {
                const std::string staged = sys::join(work, "x_" + p.id), into = sys::join(sys::dataDir(), p.files[z].into);
                sys::removeTree(staged);
                ok = sys::unzip(zips[z], staged, err);
                if (ok) {
                    std::vector<std::string> files;
                    sys::listFiles(staged, files, 4);
                    sys::makeDirs(into);
                    for (auto& rel : files) {
                        const std::string from = sys::join(staged, rel), to = sys::join(into, sys::fileName(rel));
                        if (!MoveFileExW(sys::widen(from).c_str(), sys::widen(to).c_str(), MOVEFILE_REPLACE_EXISTING)) {
                            // an identical file that a running engine holds open is fine
                            if (sys::fileSize(from) == sys::fileSize(to)) continue;
                            ok = false; err = "cannot replace " + sys::fileName(rel) + ": stop the model and try again"; break;
                        }
                    }
                }
                sys::removeTree(staged);
            }
            if (ok) for (auto& z : zips) sys::removeFile(z);
        }
    }
    std::lock_guard<std::mutex> g(m_);
    st_.running = false; st_.done = ok; st_.failed = !ok; st_.error = ok ? "" : err;
    if (!ok) sys::log("download failed: " + err);
    running_ = false;
}

// Downloads to <dest>.part (resuming), verifies the checksum, then renames to dest.
bool Downloader::fetch(const PackFile& f, const std::string& dest, std::string& err) {
    const std::string part = dest + ".part";
    sys::makeDirs(dest.substr(0, dest.find_last_of('\\')));
    unsigned long long got = sys::fileSize(part);
    if (got > f.size) { sys::removeFile(part); got = 0; }
    Sha256 sha;
    std::vector<char> buf(1 << 20);
    if (got) {                                       // hash what is already on disk
        FILE* r = _wfopen(sys::widen(part).c_str(), L"rb");
        if (!r) { err = "cannot read the partial file"; return false; }
        { std::lock_guard<std::mutex> g(m_); st_.phase = "Checking partial file"; }
        size_t n;
        while (!cancel_ && (n = fread(buf.data(), 1, buf.size(), r)) > 0) { sha.add(buf.data(), n); have_ += n; }
        fclose(r);
        if (cancel_) return false;
        { std::lock_guard<std::mutex> g(m_); st_.phase = "Downloading"; }
    }
    if (got < f.size) {
        std::wstring url = sys::widen(f.url);
        URL_COMPONENTSW uc = {}; uc.dwStructSize = sizeof uc;
        wchar_t host[256], path[4096];
        uc.lpszHostName = host; uc.dwHostNameLength = 256; uc.lpszUrlPath = path; uc.dwUrlPathLength = 4096;
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) { err = "bad url"; return false; }
        Handle session, conn, req;
        session.h = WinHttpOpen(L"DopplersLLMPlay/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
        if (session.h) { WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 60000); conn.h = WinHttpConnect(session.h, host, uc.nPort, 0); }
        if (conn.h) req.h = WinHttpOpenRequest(conn.h, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!req.h) { err = "cannot open the connection"; return false; }
        std::wstring hdr = got ? L"Range: bytes=" + std::to_wstring(got) + L"-\r\n" : L"";
        if (!WinHttpSendRequest(req.h, hdr.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : hdr.c_str(), hdr.empty() ? 0 : (DWORD)-1L,
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(req.h, nullptr)) {
            err = "request failed (" + std::to_string(GetLastError()) + ")"; return false;
        }
        DWORD code = 0, len = sizeof code;
        WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &len, nullptr);
        if (got && code == 200) { sys::removeFile(part); err = "the server ignored the resume request"; return false; }
        if (code != 200 && code != 206) { err = "HTTP " + std::to_string(code); return false; }
        FILE* out = _wfopen(sys::widen(part).c_str(), got ? L"ab" : L"wb");
        if (!out) { err = "cannot write " + part; return false; }
        bool ok = true;
        while (!cancel_) {
            DWORD n = 0;
            if (!WinHttpReadData(req.h, buf.data(), (DWORD)buf.size(), &n)) { err = "connection lost"; ok = false; break; }
            if (!n) break;
            if (fwrite(buf.data(), 1, n, out) != n) { err = "disk write failed (disk full?)"; ok = false; break; }
            sha.add(buf.data(), n); got += n; have_ += n;
        }
        if (fclose(out) != 0) { err = "disk write failed (disk full?)"; ok = false; }
        if (cancel_ || !ok) return false;
    }
    if (got != f.size) { err = "incomplete download"; return false; }
    if (!f.sha256.empty() && sha.hex() != f.sha256) { sys::removeFile(part); err = "checksum mismatch, the file was removed"; return false; }
    if (!MoveFileExW(sys::widen(part).c_str(), sys::widen(dest).c_str(), MOVEFILE_REPLACE_EXISTING)) { err = "rename failed"; return false; }
    return true;
}
