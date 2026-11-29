// DATA\settings.csv: one "key,value" line per setting. Editable by hand; read at start.
#pragma once
#include <string>
#include <map>
#include <mutex>

class Settings {
public:
    static Settings& get();
    std::string str(const std::string& key);
    int num(const std::string& key);
    void set(const std::string& key, const std::string& value);   // saves the file
private:
    Settings();
    void save();
    std::mutex m_;
    std::map<std::string, std::string> v_;
};
