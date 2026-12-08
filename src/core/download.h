// The list of files the app may need (engine, CUDA libraries, model) and a resumable, verified downloader.
// Nothing is downloaded until the user asks for it.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct PackFile {
    std::string url, name;              // name: file name on disk
    unsigned long long size = 0;
    std::string sha256;                 // lower-case hex, checked after download
    std::string into = "runtime";       // zip packs: folder under DATA the files go to
};

struct Pack {
    std::string id, label, note;
    bool required = false;              // needed for a first chat
    bool zip = false;                   // unpacked under DATA, otherwise stored in MODEL
    std::vector<PackFile> files;
    std::vector<std::string> proof;     // files under DATA that show an unpacked pack is installed
    std::vector<std::string> needs;     // packs this one cannot work without: downloaded with it
    int card = 0;                       // smallest card set that includes it: 1 = 12 GB, 2 = 16 GB, 3 = 24 GB and more; 0 = none
    unsigned long long bytes() const;
};

std::vector<Pack> catalog();
bool packInstalled(const Pack& p);
int cudaDriverMajor();                  // CUDA version the NVIDIA driver supports, 0 without an NVIDIA driver

struct DownloadState {
    bool running = false, failed = false, done = false;
    std::string phase, file, error;
    unsigned long long have = 0, total = 0;
    double bytesPerSecond = 0;
};

class Downloader {
public:
    static Downloader& get();
    ~Downloader();
    bool start(const std::vector<std::string>& packIds, std::string& err);
    void cancel() { cancel_ = true; }
    bool running() const { return running_; }
    DownloadState state();
private:
    void run(std::vector<Pack> packs);
    bool fetch(const PackFile& f, const std::string& dest, std::string& err);
    std::thread th_;
    std::atomic<bool> cancel_{false}, running_{false};
    std::atomic<unsigned long long> have_{0}, total_{0};
    std::mutex m_;
    DownloadState st_;
    double speedAt_ = 0, speed_ = 0;
    unsigned long long speedHave_ = 0;
};
