// Web users: "user,password_md5,enabled" lines in DATA\users.csv. Shared by the app and PlayUsers.exe.
#pragma once
#include <string>
#include <vector>

struct User { std::string name, md5; bool enabled = true; };

namespace users {
std::string md5Hex(const std::string& data);
bool validName(const std::string& name, std::string& why);
std::vector<User> load(const std::string& file);
bool save(const std::string& file, const std::vector<User>& list);
// the enabled user with this name (any letter case), false when there is none
bool find(const std::string& file, const std::string& name, User& out);
}
