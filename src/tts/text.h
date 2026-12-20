// What the two text readers share. All their characters lie in the first 65536 of Unicode, so wstring holds them.
#pragma once
#include <cstdint>
#include <functional>
#include <regex>
#include <string>
#include <vector>

namespace tts {

// the content of a .gz file; empty when it is not one
std::string gunzip(const std::string& packed);

std::wstring wide(const std::string& s);
std::string utf8(const std::wstring& s);
std::wstring nfc(const std::wstring& s);
std::wstring nfd(const std::wstring& s);
std::wstring lowered(std::wstring s);
std::wstring uppered(std::wstring s);
bool isLetter(wchar_t c);
bool isWordChar(wchar_t c);                 // a letter, a digit or the underscore
std::wstring collapse(const std::wstring& s);       // runs of white space to one space, none at the ends
std::wstring replaced(std::wstring s, const std::wstring& from, const std::wstring& to);

// every match of re, rewritten by say(match, position in text); say returns false to leave that place as it is
std::wstring rewrite(const std::wstring& text, const std::wregex& re,
                     const std::function<bool(const std::wsmatch&, size_t, std::wstring&)>& say);

// what goes into a voice model
struct Said {
    std::vector<int64_t> ids, stress;
};

// English: the dictionary is the text of cmudict.dict; own words (word -> sounds) are asked before it
class English {
public:
    void dictionary(const std::string& text);
    Said phonemize(const std::string& text, const std::vector<std::string>& symbols,
                   const std::vector<std::pair<std::string, std::string>>& own) const;     // empty: nothing to say
private:
    std::vector<std::pair<std::string, std::string>> words_;     // sorted by word
};

// Ukrainian: the packed stress dictionary of liltts (stress.bin, unpacked)
class Ukrainian {
public:
    bool dictionary(std::string data, std::string& err);
    Said phonemize(const std::string& text) const;                // empty: nothing to say
    // the positions of the stress marks of a form in characters; false for a form the dictionary does not have
    bool lookup(const std::wstring& word, std::vector<int>& positions) const;
    bool loaded() const { return !data_.empty(); }
private:
    std::string data_;
    std::vector<size_t> first_, offsets_;
    size_t start_ = 0;
};

}  // namespace tts
