#include "core/users.h"
#include "util/sys.h"
#include <bcrypt.h>

namespace users {

std::string md5Hex(const std::string& data) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    unsigned char d[16] = {};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_MD5_ALGORITHM, nullptr, 0) != 0) return "";
    const bool ok = BCryptHash(alg, nullptr, 0, (PUCHAR)data.data(), (ULONG)data.size(), d, 16) == 0;
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return "";
    std::string s; char b[3];
    for (unsigned char c : d) { snprintf(b, sizeof b, "%02x", c); s += b; }
    return s;
}

// A name is also a folder name under OUTPUT, so only plain characters are allowed.
bool validName(const std::string& name, std::string& why) {
    const std::string l = sys::lower(name);
    if (name.empty() || name.size() > 32) { why = "the name needs 1 to 32 characters"; return false; }
    if (l.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-") != std::string::npos) {
        why = "use Latin letters, digits, dot, dash and underscore only"; return false;
    }
    if (name.front() == '.' || name.back() == '.') { why = "the name cannot start or end with a dot"; return false; }
    const std::string stem = l.substr(0, l.find('.'));
    bool device = stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" ||
                  (stem.size() == 4 && (stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0) && isdigit((unsigned char)stem[3]));
    if (l == "default" || l == "anonymous" || device) { why = "this name is reserved"; return false; }
    return true;
}

std::vector<User> load(const std::string& file) {
    std::vector<User> out;
    std::string text, why;
    if (!sys::readFile(file, text)) return out;
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        const std::string line = sys::trim(text.substr(p, e - p));
        p = e + 1;
        if (line.empty() || line[0] == '#') continue;
        const size_t a = line.find(','), b = a == std::string::npos ? a : line.find(',', a + 1);
        if (a == std::string::npos) continue;
        User u;
        u.name = sys::trim(line.substr(0, a));
        u.md5 = sys::lower(sys::trim(line.substr(a + 1, b == std::string::npos ? b : b - a - 1)));
        if (b != std::string::npos) {
            const std::string en = sys::lower(sys::trim(line.substr(b + 1)));
            u.enabled = !(en == "no" || en == "0" || en == "false" || en == "off");
        }
        if (u.md5.size() != 32 || u.md5.find_first_not_of("0123456789abcdef") != std::string::npos || !validName(u.name, why)) continue;
        bool seen = false;
        for (auto& x : out) seen |= sys::lower(x.name) == sys::lower(u.name);
        if (!seen) out.push_back(u);
    }
    return out;
}

bool save(const std::string& file, const std::vector<User>& list) {
    std::string o = "# Dopplers LLM Play web users. Passwords are MD5 hashes: edit them with PlayUsers.exe.\r\n"
                    "# user,password_md5,enabled\r\n";
    for (auto& u : list) o += u.name + "," + u.md5 + "," + (u.enabled ? "yes" : "no") + "\r\n";
    return sys::writeFile(file, o);
}

bool find(const std::string& file, const std::string& name, User& out) {
    for (auto& u : load(file))
        if (u.enabled && sys::lower(u.name) == sys::lower(name)) { out = u; return true; }
    return false;
}

}  // namespace users
