// PlayUsers.exe: adds and edits the web users of Dopplers LLM Play. Lives in DATA, next to users.csv.
// Without arguments it shows a menu. Changes take effect at once, the app does not need a restart.
#include "core/users.h"
#include "util/sys.h"
#include <cstdio>
#include <iostream>

namespace {
std::string file() { return sys::join(sys::exeDir(), "users.csv"); }

bool readLine(std::string& out, bool hidden) {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (!GetConsoleMode(in, &mode)) {                        // piped input
        if (!std::getline(std::cin, out)) return false;
        while (!out.empty() && (out.back() == '\r' || out.back() == '\n')) out.pop_back();
        return true;
    }
    if (hidden) SetConsoleMode(in, mode & ~ENABLE_ECHO_INPUT);
    wchar_t buf[512]; DWORD n = 0;
    const BOOL ok = ReadConsoleW(in, buf, 511, &n, nullptr);
    if (hidden) { SetConsoleMode(in, mode); printf("\n"); }
    if (!ok) return false;
    std::wstring w(buf, n);
    while (!w.empty() && (w.back() == L'\r' || w.back() == L'\n')) w.pop_back();
    out = sys::narrow(w);
    return true;
}
std::string ask(const char* what, bool hidden = false) {
    printf("%s: ", what); fflush(stdout);
    std::string s;
    if (!readLine(s, hidden)) exit(1);
    return s;
}
int fail(const std::string& why) { printf("Not done: %s.\n", why.c_str()); return 1; }

int indexOf(const std::vector<User>& v, const std::string& name) {
    for (size_t i = 0; i < v.size(); i++) if (sys::lower(v[i].name) == sys::lower(name)) return (int)i;
    return -1;
}

bool newPassword(std::string& md5) {
    const std::string a = ask("New password", true);
    if (a.size() < 6) { fail("the password needs at least 6 characters"); return false; }
    if (ask("Repeat the password", true) != a) { fail("the two passwords differ"); return false; }
    md5 = users::md5Hex(a);
    return !md5.empty();
}

int command(const std::string& cmd, std::string name) {
    std::vector<User> v = users::load(file());
    if (cmd == "list") {
        if (v.empty()) printf("There are no users yet.\n");
        for (auto& u : v) printf("  %-32s %s\n", u.name.c_str(), u.enabled ? "enabled" : "disabled");
        return 0;
    }
    if (cmd != "add" && cmd != "passwd" && cmd != "remove" && cmd != "enable" && cmd != "disable")
        return fail("commands are: list, add, passwd, remove, enable, disable");
    if (name.empty()) name = ask("User name");
    const int i = indexOf(v, name);
    if (cmd == "add") {
        std::string why;
        if (!users::validName(name, why)) return fail(why);
        if (i >= 0) return fail("this user exists already");
        User u; u.name = name;
        if (!newPassword(u.md5)) return 1;
        v.push_back(u);
    } else {
        if (i < 0) return fail("there is no such user");
        if (cmd == "passwd") { if (!newPassword(v[i].md5)) return 1; }
        else if (cmd == "remove") {
            if (ask("Remove this user? Their chats stay in the OUTPUT folder. Type yes") != "yes") return fail("cancelled");
            v.erase(v.begin() + i);
        } else v[i].enabled = cmd == "enable";
    }
    if (!users::save(file(), v)) return fail("users.csv cannot be written");
    printf("Done.\n");
    return 0;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc > 1) return command(sys::narrow(argv[1]), argc > 2 ? sys::narrow(argv[2]) : "");
    for (;;) {
        printf("\nDopplers LLM Play - web users\n");
        command("list", "");
        printf("\n 1 add user   2 set password   3 remove user   4 enable   5 disable   0 exit\n");
        const std::string c = ask("Choose");
        static const char* names[] = {"", "add", "passwd", "remove", "enable", "disable"};
        if (c == "0" || c.empty()) return 0;
        if (c.size() == 1 && c[0] >= '1' && c[0] <= '5') command(names[c[0] - '0'], "");
    }
}
