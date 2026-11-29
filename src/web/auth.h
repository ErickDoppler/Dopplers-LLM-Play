// Web logins: one-time codes, sessions, anonymous visitors and the lockout after wrong passwords.
#pragma once
#include <map>
#include <mutex>
#include <string>
#include <vector>

class Auth {
public:
    static Auth& get();
    std::string challenge(const std::string& address);                  // "" when too many are open
    // reply = MD5(code + MD5(password)); returns a session token, "" on failure (why is set)
    std::string login(const std::string& address, const std::string& user, const std::string& code,
                      const std::string& reply, std::string& why);
    // checks the reply only (the desktop window uses it); user receives the stored spelling of the name
    bool check(const std::string& address, std::string& user, const std::string& code, const std::string& reply, std::string& why);
    std::string sessionUser(const std::string& token);                  // "" when the session is gone
    void logout(const std::string& token);
    std::string newVisitor(const std::string& address);                 // anonymous token, "" when full
    bool visitor(const std::string& token);                             // true and refreshed when known
    void dropVisitor(const std::string& token);
    std::vector<std::string> expiredVisitors();                         // removed from the list
private:
    struct Session { std::string user, md5; double seen; };
    struct Visitor { std::string address; double seen; };
    struct Code { std::string address; double made; };
    struct Fails { int count = 0; double until = 0, last = 0; };
    std::mutex m_;
    std::map<std::string, Session> sessions_;
    std::map<std::string, Visitor> visitors_;
    std::map<std::string, Code> codes_;
    std::map<std::string, Fails> fails_;
};
