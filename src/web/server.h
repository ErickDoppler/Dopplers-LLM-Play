// Built-in web server. Two listeners:
//  * desktop: plain HTTP on this PC only, opened with a random key, full control (the app's own window);
//  * web: for browsers, off unless switched on, HTTPS, with logins and anonymous visitors.
#pragma once
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "util/json.h"

class TlsContext;

class WebServer {
public:
    static WebServer& get();
    bool start(std::string& err);          // the desktop listener, then the web one when it is switched on
    void stop();
    void restartWeb();                     // after a settings change
    std::string url() const;               // desktop address including the key
    std::string origin() const;            // http://127.0.0.1:<port>
    std::string webAddress();              // of the web access on this PC, "" when off
private:
    struct Listener {
        unsigned long long socket = 0;
        int port = 0;
        bool web = false, hostCheck = true;
        std::shared_ptr<TlsContext> tls;
        std::thread th;
        std::atomic<bool> running{false};
    };
    struct Req {
        std::string method, path, query, body, address;
        std::map<std::string, std::string> h;
    };
    bool open(Listener& l, int port, bool allInterfaces, int tries, std::string& err);
    void close(Listener& l);
    void accept(Listener* l);
    void handle(unsigned long long socket, std::string address, bool web, int port, bool hostCheck, std::shared_ptr<TlsContext> tls);
    Json webInfo();
    Listener desktop_, web_;
    std::string key_;
    std::mutex webMutex_, stateMutex_;
    std::string webError_, desktopUser_ = "default";
    std::map<std::string, int> perAddress_;
    std::atomic<int> connections_{0};
    std::atomic<bool> restart_{false}, quit_{false};
    std::thread keeper_;
};
