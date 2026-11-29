// Small built-in web server over winsock. Milestone 1: this PC only, one user ("default"), access by key.
#pragma once
#include <atomic>
#include <string>
#include <thread>

class WebServer {
public:
    static WebServer& get();
    bool start(int port, std::string& err);
    void stop();
    std::string url() const;          // includes the access key
    std::string origin() const;       // http://127.0.0.1:<port>
private:
    void handle(unsigned long long socket);
    unsigned long long listen_ = 0;
    int port_ = 0;
    std::string key_;
    std::atomic<bool> running_{false};
    std::atomic<int> connections_{0};
    std::thread th_;
};
