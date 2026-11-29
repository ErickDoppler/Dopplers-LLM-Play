#include "core/gpumon.h"
#include "util/sys.h"
#include <dxgi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <cstdio>
#include <vector>

namespace {
struct Info { std::string name, luid, driver; unsigned long long dedicated = 0, shared = 0; unsigned vendor = 0; };

std::vector<Info> list() {
    std::vector<Info> out;
    IDXGIFactory1* f = nullptr;
    static const IID factory = {0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}};
    static const IID device = {0x54ec77fa, 0x1377, 0x44e6, {0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c}};
    if (CreateDXGIFactory1(factory, (void**)&f) != S_OK) return out;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; f->EnumAdapters1(i, &a) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 d;
        if (a->GetDesc1(&d) == S_OK && !(d.Flags & 2 /* software */)) {
            Info x;
            x.name = sys::narrow(d.Description);
            char b[64]; snprintf(b, sizeof b, "0x%08lX_0x%08lX", (unsigned long)d.AdapterLuid.HighPart, (unsigned long)d.AdapterLuid.LowPart);
            x.luid = b; x.vendor = d.VendorId; x.dedicated = d.DedicatedVideoMemory; x.shared = d.SharedSystemMemory;
            LARGE_INTEGER v;
            if (a->CheckInterfaceSupport(device, &v) == S_OK) {
                snprintf(b, sizeof b, "%u.%u.%u.%u", HIWORD(v.HighPart), LOWORD(v.HighPart), HIWORD(v.LowPart), LOWORD(v.LowPart));
                x.driver = b;
            }
            out.push_back(x);
        }
        a->Release();
    }
    f->Release();
    return out;
}

// "…pid_12_luid_0x00000000_0x0000A1B2_phys_0_eng_3_engtype_Compute" -> luid and engine type
bool split(const std::string& instance, std::string& luid, std::string& type) {
    const size_t l = instance.find("luid_"), p = instance.find("_phys_");
    if (l == std::string::npos || p == std::string::npos || p <= l) return false;
    luid = instance.substr(l + 5, p - l - 5);
    const size_t t = instance.find("engtype_");
    type = t == std::string::npos ? "" : instance.substr(t + 8);
    return true;
}
}  // namespace

namespace gpumon {
std::string adapters() {
    std::string o;
    for (auto& x : list())
        o += x.name + "  (vendor " + (x.vendor == 0x8086 ? "Intel" : x.vendor == 0x10DE ? "NVIDIA" : x.vendor == 0x1002 ? "AMD" : std::to_string(x.vendor)) +
             ", own memory " + sys::humanSize(x.dedicated) + ", shared " + sys::humanSize(x.shared) + ", driver " + x.driver + ", luid " + x.luid + ")\n";
    return o.empty() ? "no graphics adapter found\n" : o;
}
std::string mainAdapter() {
    std::string name; unsigned long long best = 0;
    for (auto& x : list()) if (name.empty() || x.dedicated > best) { best = x.dedicated; name = x.name; }
    return name;
}
unsigned long long mainAdapterMemory() {
    unsigned long long best = 0;
    for (auto& x : list()) if (x.dedicated > best) best = x.dedicated;
    return best;
}
}

void GpuWatch::start(unsigned long pid) {
    stop();
    quit_ = false; seen_.clear(); timeline_.clear(); error_.clear(); samples_ = 0;
    th_ = std::thread([this, pid] { run(pid); });
}
void GpuWatch::stop() {
    quit_ = true;
    if (th_.joinable()) th_.join();
}

void GpuWatch::run(unsigned long pid) {
    PDH_HQUERY q = nullptr;
    PDH_HCOUNTER use = nullptr, own = nullptr, shared = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &q) != ERROR_SUCCESS) { error_ = "performance counters are not available"; return; }
    const std::wstring me = L"pid_" + std::to_wstring(pid) + L"_";
    if (PdhAddEnglishCounterW(q, (L"\\GPU Engine(" + me + L"*)\\Utilization Percentage").c_str(), 0, &use) != ERROR_SUCCESS) {
        error_ = "this Windows has no GPU counters"; PdhCloseQuery(q); return;
    }
    PdhAddEnglishCounterW(q, (L"\\GPU Process Memory(" + me + L"*)\\Dedicated Usage").c_str(), 0, &own);
    PdhAddEnglishCounterW(q, (L"\\GPU Process Memory(" + me + L"*)\\Shared Usage").c_str(), 0, &shared);
    auto read = [](PDH_HCOUNTER c, std::vector<std::pair<std::string, double>>& out) {
        out.clear();
        if (!c) return;
        DWORD bytes = 0, count = 0;
        if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &bytes, &count, nullptr) != (PDH_STATUS)PDH_MORE_DATA || !bytes) return;
        std::vector<char> buf(bytes);
        auto* items = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf.data();
        if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &bytes, &count, items) != ERROR_SUCCESS) return;
        for (DWORD i = 0; i < count; i++)
            if (items[i].FmtValue.CStatus == ERROR_SUCCESS || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
                out.push_back({sys::narrow(items[i].szName), items[i].FmtValue.doubleValue});
    };
    const auto names = list();
    const double start = sys::now();
    PdhCollectQueryData(q);
    while (!quit_) {
        for (int i = 0; i < 10 && !quit_; i++) Sleep(100);
        // the wildcard is expanded when the counter is added: add it again for engines that appeared later
        PDH_HQUERY q2 = nullptr;
        if (PdhCollectQueryData(q) != ERROR_SUCCESS) continue;
        std::vector<std::pair<std::string, double>> u, d, s;
        read(use, u); read(own, d); read(shared, s);
        (void)q2;
        std::map<std::string, std::map<std::string, double>> engines;
        std::map<std::string, std::pair<double, double>> memory;
        std::string luid, type;
        for (auto& x : u) if (split(x.first, luid, type)) engines[luid][type] += x.second;
        for (auto& x : d) if (split(x.first, luid, type)) memory[luid].first += x.second;
        for (auto& x : s) if (split(x.first, luid, type)) memory[luid].second += x.second;
        samples_++;
        char b[64]; snprintf(b, sizeof b, "t=%5.1f s", sys::now() - start);
        std::string line = b;
        for (auto& n : names) {
            auto e = engines.find(n.luid);
            auto m = memory.find(n.luid);
            if (e == engines.end() && m == memory.end()) continue;
            double busiest = 0; std::string which;
            if (e != engines.end()) for (auto& k : e->second) if (k.second > busiest) { busiest = k.second; which = k.first; }
            Adapter& a = seen_[n.name];
            a.sum += busiest; if (busiest > a.peak) a.peak = busiest;
            const double dm = m == memory.end() ? 0 : m->second.first, sm = m == memory.end() ? 0 : m->second.second;
            if (dm > a.dedicated) a.dedicated = dm;
            if (sm > a.shared) a.shared = sm;
            snprintf(b, sizeof b, " %.0f%% %s", busiest, which.c_str());
            line += " | " + n.name + ":" + b + ", own " + sys::humanSize((unsigned long long)dm) + ", shared " + sys::humanSize((unsigned long long)sm);
        }
        if (timeline_.size() < 200000) timeline_ += line + "\n";
    }
    PdhCloseQuery(q);
}

std::string GpuWatch::summary() const {
    if (!error_.empty()) return error_ + "\n";
    if (seen_.empty()) return "the program used no graphics adapter\n";
    std::string o;
    for (auto& kv : seen_) {
        char b[96];
        snprintf(b, sizeof b, ": average %.0f%%, peak %.0f%%", samples_ ? kv.second.sum / samples_ : 0.0, kv.second.peak);
        o += kv.first + b + ", peak own memory " + sys::humanSize((unsigned long long)kv.second.dedicated) +
             ", peak shared memory " + sys::humanSize((unsigned long long)kv.second.shared) + "\n";
    }
    return o;
}
double GpuWatch::peakUse() const {
    if (!error_.empty() || !samples_) return -1;
    double p = 0;
    for (auto& kv : seen_) if (kv.second.peak > p) p = kv.second.peak;
    return p;
}
