#include "web/auth.h"
#include "core/users.h"
#include "util/sys.h"

namespace {
const double kCodeLife = 120, kSessionIdle = 7 * 24 * 3600.0, kVisitorIdle = 15 * 60.0, kLock = 5 * 60.0;
std::string usersFile() { return sys::join(sys::dataDir(), "users.csv"); }
bool equal(const std::string& a, const std::string& b) {           // time does not depend on where they differ
    if (a.size() != b.size()) return false;
    unsigned char d = 0;
    for (size_t i = 0; i < a.size(); i++) d |= (unsigned char)(a[i] ^ b[i]);
    return d == 0;
}
}

Auth& Auth::get() { static Auth a; return a; }

std::string Auth::challenge(const std::string& address) {
    std::lock_guard<std::mutex> g(m_);
    const double t = sys::now();
    int mine = 0;
    for (auto it = codes_.begin(); it != codes_.end();) {
        if (t - it->second.made > kCodeLife) it = codes_.erase(it);
        else { mine += it->second.address == address; ++it; }
    }
    if (mine >= 20 || codes_.size() >= 2000) return "";
    const std::string c = sys::randomHex(16);
    codes_[c] = {address, t};
    return c;
}

bool Auth::check(const std::string& address, std::string& user, const std::string& code, const std::string& reply, std::string& why) {
    std::lock_guard<std::mutex> g(m_);
    const double t = sys::now();
    if (fails_.size() > 5000) fails_.clear();
    // two counters: this name from this address, and this address with any name
    const std::string k1 = "u|" + address + "|" + sys::lower(user.substr(0, 40)), k2 = "a|" + address;
    for (const std::string& k : {k1, k2}) {
        Fails& f = fails_[k];
        if (f.until > t) { why = "too many wrong passwords: try again in a few minutes"; return false; }
        if (t - f.last > kLock) f.count = 0;
    }
    auto it = codes_.find(code);
    const bool fresh = it != codes_.end() && it->second.address == address && t - it->second.made <= kCodeLife;
    if (it != codes_.end()) codes_.erase(it);                      // a code works once
    if (!fresh) { why = "the login code expired: try again"; return false; }
    User u;
    const bool known = users::find(usersFile(), user, u);
    const std::string expect = users::md5Hex(code + (known ? u.md5 : sys::randomHex(16)));
    if (!equal(expect, sys::lower(reply)) || !known) {
        Fails& a = fails_[k1]; a.last = t; if (++a.count >= 5) { a.until = t + kLock; a.count = 0; }
        Fails& b = fails_[k2]; b.last = t; if (++b.count >= 20) { b.until = t + kLock; b.count = 0; }
        sys::log("wrong password from " + address);
        why = "wrong user name or password";
        return false;
    }
    fails_.erase(k1);
    user = u.name;
    return true;
}

std::string Auth::login(const std::string& address, const std::string& user, const std::string& code,
                        const std::string& reply, std::string& why) {
    std::string name = user;
    if (!check(address, name, code, reply, why)) return "";
    User u;
    if (!users::find(usersFile(), name, u)) { why = "wrong user name or password"; return ""; }
    std::lock_guard<std::mutex> g(m_);
    for (auto it = sessions_.begin(); it != sessions_.end();)
        it = sys::now() - it->second.seen > kSessionIdle ? sessions_.erase(it) : std::next(it);
    if (sessions_.size() >= 500) sessions_.clear();
    const std::string token = sys::randomHex(24);
    sessions_[token] = {u.name, u.md5, sys::now()};
    return token;
}

std::string Auth::sessionUser(const std::string& token) {
    std::lock_guard<std::mutex> g(m_);
    auto it = sessions_.find(token);
    if (it == sessions_.end()) return "";
    User u;
    // a removed or disabled user, or a changed password, ends the session
    if (sys::now() - it->second.seen > kSessionIdle || !users::find(usersFile(), it->second.user, u) || u.md5 != it->second.md5) {
        sessions_.erase(it); return "";
    }
    it->second.seen = sys::now();
    return it->second.user;
}

void Auth::logout(const std::string& token) { std::lock_guard<std::mutex> g(m_); sessions_.erase(token); }

std::string Auth::newVisitor(const std::string& address) {
    std::lock_guard<std::mutex> g(m_);
    int mine = 0;
    for (auto& kv : visitors_) mine += kv.second.address == address;
    if (mine >= 12 || visitors_.size() >= 100) return "";
    const std::string token = sys::randomHex(16);
    visitors_[token] = {address, sys::now()};
    return token;
}
bool Auth::visitor(const std::string& token) {
    std::lock_guard<std::mutex> g(m_);
    auto it = visitors_.find(token);
    if (it == visitors_.end()) return false;
    it->second.seen = sys::now();
    return true;
}
void Auth::dropVisitor(const std::string& token) { std::lock_guard<std::mutex> g(m_); visitors_.erase(token); }
std::vector<std::string> Auth::expiredVisitors() {
    std::lock_guard<std::mutex> g(m_);
    std::vector<std::string> out;
    for (auto it = visitors_.begin(); it != visitors_.end();) {
        if (sys::now() - it->second.seen > kVisitorIdle) { out.push_back(it->first); it = visitors_.erase(it); }
        else ++it;
    }
    return out;
}
