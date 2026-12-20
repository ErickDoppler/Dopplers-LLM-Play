// English text -> the sound symbols of the English voice. The same reading as trainer/english/english.py, which the voice
// was trained with: a change in one needs the same change in the other.
#include "tts/text.h"
#include <algorithm>
#include <cstring>
#include <cwctype>
#include <map>
#include <set>

namespace tts {
namespace {

using std::wstring;
using std::wregex;
using Units = std::vector<std::string>;

const wstring kPunctuation = L",.?!;:\"'()\u2014\u2026";
const std::map<std::string, std::vector<std::string>> kArpabet = {
    {"AA", {"ɑ"}}, {"AE", {"æ"}}, {"AH", {"ʌ"}}, {"AO", {"ɔ"}}, {"AW", {"aʊ"}}, {"AY", {"aɪ"}}, {"B", {"b"}}, {"CH", {"t͡ʃ"}},
    {"D", {"d"}}, {"DH", {"ð"}}, {"EH", {"ɛ"}}, {"ER", {"ɝ"}}, {"EY", {"eɪ"}}, {"F", {"f"}}, {"G", {"ɡ"}}, {"HH", {"h"}},
    {"IH", {"ɪ"}}, {"IY", {"i"}}, {"JH", {"d͡ʒ"}}, {"K", {"k"}}, {"L", {"l"}}, {"M", {"m"}}, {"N", {"n"}}, {"NG", {"ŋ"}},
    {"OW", {"oʊ"}}, {"OY", {"ɔɪ"}}, {"P", {"p"}}, {"R", {"ɹ"}}, {"S", {"s"}}, {"SH", {"ʃ"}}, {"T", {"t"}}, {"TH", {"θ"}},
    {"UH", {"ʊ"}}, {"UW", {"u"}}, {"V", {"v"}}, {"W", {"w"}}, {"Y", {"j"}}, {"Z", {"z"}}, {"ZH", {"ʒ"}}};
const std::map<wstring, wstring> kAbbreviations = {
    {L"mr", L"mister"}, {L"mrs", L"missus"}, {L"ms", L"miz"}, {L"dr", L"doctor"}, {L"st", L"saint"}, {L"mt", L"mount"},
    {L"jr", L"junior"}, {L"sr", L"senior"}, {L"prof", L"professor"}, {L"capt", L"captain"}, {L"col", L"colonel"},
    {L"gen", L"general"}, {L"lt", L"lieutenant"}, {L"sgt", L"sergeant"}, {L"rev", L"reverend"}, {L"vs", L"versus"},
    {L"etc", L"et cetera"}, {L"e.g", L"for example"}, {L"i.e", L"that is"}};

const wchar_t* const kOnes[] = {L"zero", L"one", L"two", L"three", L"four", L"five", L"six", L"seven", L"eight", L"nine", L"ten",
    L"eleven", L"twelve", L"thirteen", L"fourteen", L"fifteen", L"sixteen", L"seventeen", L"eighteen", L"nineteen"};
const wchar_t* const kTens[] = {L"", L"", L"twenty", L"thirty", L"forty", L"fifty", L"sixty", L"seventy", L"eighty", L"ninety"};

// numbers in words, as num2words writes them
wstring small(unsigned long long n) {
    if (n < 20) return kOnes[n];
    if (n < 100) return wstring(kTens[n / 10]) + (n % 10 ? L"-" + wstring(kOnes[n % 10]) : L"");
    if (n < 1000) return wstring(kOnes[n / 100]) + L" hundred" + (n % 100 ? L" and " + small(n % 100) : L"");
    const std::pair<unsigned long long, const wchar_t*> scales[] = {
        {1000000000000ULL, L"trillion"}, {1000000000ULL, L"billion"}, {1000000ULL, L"million"}, {1000ULL, L"thousand"}};
    for (auto& s : scales) {
        if (n < s.first) continue;
        const unsigned long long rest = n % s.first;
        return small(n / s.first) + L" " + s.second + (rest ? (rest < 100 ? L" and " : L" ") + small(rest) : L"");
    }
    return L"";
}
wstring cardinal(const wstring& digits) {               // digits, commas allowed
    wstring d;
    for (wchar_t c : digits) if (c >= L'0' && c <= L'9' && !(d.empty() && c == L'0')) d += c;
    if (d.size() > 15) {                                // too long to name: digit by digit
        wstring out;
        for (wchar_t c : d) { if (!out.empty()) out += L' '; out += kOnes[c - L'0']; }
        return out;
    }
    return small(d.empty() ? 0 : std::stoull(d));
}
wstring ordinal(const wstring& digits) {
    static const std::map<wstring, wstring> irregular = {{L"one", L"first"}, {L"two", L"second"}, {L"three", L"third"},
        {L"five", L"fifth"}, {L"eight", L"eighth"}, {L"nine", L"ninth"}, {L"twelve", L"twelfth"}};
    wstring words = cardinal(digits);
    size_t at = words.size();
    while (at && words[at - 1] >= L'a' && words[at - 1] <= L'z') at--;
    const wstring last = words.substr(at);
    auto it = irregular.find(last);
    const wstring turned = it != irregular.end() ? it->second
        : !last.empty() && last.back() == L'y' ? last.substr(0, last.size() - 1) + L"ieth" : last + L"th";
    return words.substr(0, at) + turned;
}
wstring year(int value) {
    const int high = value / 100, low = value % 100;
    if (high % 10 == 0 && low < 10) return small((unsigned)value);
    return small((unsigned)high) + L" " + (low == 0 ? wstring(L"hundred") : low < 10 ? L"oh-" + wstring(kOnes[low]) : small((unsigned)low));
}
wstring say(const wstring& words) { return L" " + words + L" "; }

wstring normalize(wstring text) {
    for (wchar_t& c : text) {
        switch (c) {
        case 0x2018: case 0x2019: case L'`': case 0x02bc: c = L'\''; break;
        case 0x201c: case 0x201d: case 0x201e: case 0x00ab: case 0x00bb: c = L'"'; break;
        case 0x2013: case 0x2015: c = 0x2014; break;
        case 0x2011: c = L'-'; break;
        case L'[': case L'{': c = L'('; break;
        case L']': case L'}': c = L')'; break;
        default: break;
        }
    }
    text = nfc(text);
    static const wregex dots(L"\\.{3,}"), dash(L"-{2,}|\\s-\\s|^-\\s");
    text = std::regex_replace(std::regex_replace(text, dots, L"\u2026"), dash, L"\u2014");

    static const wregex abbreviation(L"\\b(prof|capt|e\\.g|i\\.e|mrs|col|gen|sgt|rev|etc|mr|ms|dr|st|mt|jr|sr|lt|vs)\\.",
                                     std::regex::icase);
    text = rewrite(text, abbreviation, [](const std::wsmatch& m, size_t, wstring& put) {
        put = kAbbreviations.at(lowered(m.str(1)));
        return true;
    });
    text = replaced(replaced(replaced(replaced(text, L"&", L" and "), L"@", L" at "), L"+", L" plus "), L"=", L" equals ");

#define NUMBER L"\\d+(?:,\\d{3})*"
    static const wregex money(L"([$\u00a3\u20ac])(" NUMBER L")(?:\\.(\\d{1,2}))?"), clock(L"\\b(\\d{1,2}):(\\d{2})\\b"),
        percent(L"(" NUMBER L")\\s*%"), nth(L"(" NUMBER L")(st|nd|rd|th)\\b"), years(L"\\b(1[1-9]\\d\\d|20\\d\\d)\\b(?![.,]\\d)"),
        decimal(L"(" NUMBER L")\\.(\\d+)"), number(NUMBER);
#undef NUMBER
    text = rewrite(text, money, [](const std::wsmatch& m, size_t, wstring& put) {
        const wchar_t sign = m.str(1)[0];
        const wstring unit = sign == L'$' ? L"dollar" : sign == 0x20ac ? L"euro" : L"pound";
        const wstring part1 = sign == 0x00a3 ? L"penny" : L"cent";
        const wstring sum = cardinal(m.str(2));
        put = say(sum) + unit + (sum == L"one" ? L"" : L"s");
        if (m[3].matched) {
            const int part = std::stoi((m.str(3) + L"0").substr(0, 2));
            put += L" and " + say(small((unsigned)part)) + (part == 1 ? part1 : part1 == L"penny" ? wstring(L"pence") : part1 + L"s");
        }
        return true;
    });
    text = rewrite(text, clock, [](const std::wsmatch& m, size_t, wstring& put) {
        const int hour = std::stoi(m.str(1)), minute = std::stoi(m.str(2));
        put = minute == 0 ? say(small((unsigned)hour)) + (hour <= 12 ? L"o'clock" : L"hundred")
                          : say(small((unsigned)hour)) + (minute < 10 ? L"oh " : L"") + say(small((unsigned)minute));
        return true;
    });
    text = rewrite(text, percent, [](const std::wsmatch& m, size_t, wstring& put) { put = say(cardinal(m.str(1))) + L"percent"; return true; });
    text = rewrite(text, nth, [](const std::wsmatch& m, size_t, wstring& put) { put = say(ordinal(m.str(1))); return true; });
    text = rewrite(text, years, [](const std::wsmatch& m, size_t, wstring& put) { put = say(year(std::stoi(m.str(1)))); return true; });
    text = rewrite(text, decimal, [](const std::wsmatch& m, size_t, wstring& put) {
        put = say(cardinal(m.str(1))) + L"point ";
        const wstring f = m.str(2);
        for (size_t i = 0; i < f.size(); i++) put += (i ? L" " : L"") + say(kOnes[(f[i] - L'0') % 20]);
        return true;
    });
    text = rewrite(text, number, [](const std::wsmatch& m, size_t, wstring& put) { put = say(cardinal(m.str(0))); return true; });

    wstring plain;                                      // café -> cafe
    for (wchar_t c : nfd(text)) if (c < 0x300 || c > 0x36f) plain += c;
    static const wregex before(L"\\s+([,.?!;:\u2026)])");
    return collapse(std::regex_replace(plain, before, L"$1"));
}

// spelling rules for unknown words, longest first
const std::pair<const char*, const char*> kSpellings[] = {{"tion", "SH AH0 N"}, {"sion", "ZH AH0 N"}, {"igh", "AY"}, {"tch", "CH"},
    {"dge", "JH"}, {"th", "TH"}, {"sh", "SH"}, {"ch", "CH"}, {"ph", "F"}, {"wh", "W"}, {"ng", "NG"}, {"ck", "K"}, {"qu", "K W"},
    {"kn", "N"}, {"wr", "R"}, {"ee", "IY"}, {"ea", "IY"}, {"oo", "UW"}, {"ai", "EY"}, {"ay", "EY"}, {"oa", "OW"}, {"ow", "OW"},
    {"ou", "AW"}, {"oi", "OY"}, {"oy", "OY"}, {"au", "AO"}, {"aw", "AO"}, {"er", "ER"}, {"ir", "ER"}, {"ur", "ER"}, {"ar", "AA R"},
    {"or", "AO R"}, {"a", "AE"}, {"b", "B"}, {"c", "K"}, {"d", "D"}, {"e", "EH"}, {"f", "F"}, {"g", "G"}, {"h", "HH"}, {"i", "IH"},
    {"j", "JH"}, {"k", "K"}, {"l", "L"}, {"m", "M"}, {"n", "N"}, {"o", "AA"}, {"p", "P"}, {"q", "K"}, {"r", "R"}, {"s", "S"},
    {"t", "T"}, {"u", "AH"}, {"v", "V"}, {"w", "W"}, {"x", "K S"}, {"y", "IY"}, {"z", "Z"}};
const char* const kLetters[26] = {"EY1", "B IY1", "S IY1", "D IY1", "IY1", "EH1 F", "JH IY1", "EY1 CH", "AY1", "JH EY1", "K EY1",
    "EH1 L", "EH1 M", "EH1 N", "OW1", "P IY1", "K Y UW1", "AA1 R", "EH1 S", "T IY1", "Y UW1", "V IY1", "D AH1 B AH0 L Y UW0",
    "EH1 K S", "W AY1", "Z IY1"};

Units split(const std::string& s) {
    Units out;
    size_t at = 0;
    while (at < s.size()) {
        const size_t end = std::min(s.find(' ', at), s.size());
        if (end > at) out.push_back(s.substr(at, end - at));
        at = end + 1;
    }
    return out;
}
std::string bare(std::string unit) { while (!unit.empty() && unit.back() >= '0' && unit.back() <= '2') unit.pop_back(); return unit; }
bool stressMarked(const std::string& unit) { return !unit.empty() && unit.back() >= '0' && unit.back() <= '9'; }
bool vowelLetter(char c) { return std::string("aeiouy").find(c) != std::string::npos; }
const char* longSound(char c) { return c == 'a' ? "EY" : c == 'e' ? "IY" : c == 'i' ? "AY" : c == 'o' ? "OW" : c == 'u' ? "UW" : nullptr; }

Units bySpelling(std::string word) {
    word.erase(std::remove(word.begin(), word.end(), '\''), word.end());
    size_t lengthened = std::string::npos;
    const size_t n = word.size();
    if (n > 2 && word[n - 1] == 'e' && !vowelLetter(word[n - 2]) && longSound(word[n - 3])) { lengthened = n - 3; word.pop_back(); }
    Units units;
    size_t at = 0;
    while (at < word.size()) {
        if (at == lengthened) { units.push_back(longSound(word[at])); at++; continue; }
        const std::pair<const char*, const char*>* hit = nullptr;
        for (auto& s : kSpellings) if (word.compare(at, strlen(s.first), s.first) == 0) { hit = &s; break; }
        if (!hit) { at++; continue; }
        const size_t len = strlen(hit->first);
        if (!(!units.empty() && at && word[at] == word[at - 1] && len == 1 && std::string("aeiou").find(word[at]) == std::string::npos))
            for (auto& u : split(hit->second)) units.push_back(u);      // a doubled consonant sounds once
        at += len;
    }
    static const std::set<std::string> vowels = {"AA", "AE", "AH", "AO", "AW", "AY", "EH", "ER", "EY", "IH", "IY", "OW", "OY", "UH", "UW"};
    bool stressed = false;
    for (auto& u : units)
        if (vowels.count(bare(u)) && !stressMarked(u)) { u += stressed ? "0" : "1"; stressed = true; }
    return units;
}

}  // namespace

void English::dictionary(const std::string& text) {
    words_.clear();
    size_t at = 0;
    while (at < text.size()) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (line.compare(0, 3, ";;;") == 0) continue;
        line = line.substr(0, line.find('#'));
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r' || line.back() == '\t')) line.pop_back();
        const size_t gap = line.find_first_of(" \t");
        if (gap == std::string::npos) continue;
        std::string word = line.substr(0, gap);
        if (word.find('(') != std::string::npos) continue;
        for (char& c : word) c = (char)tolower((unsigned char)c);
        words_.emplace_back(word, line.substr(line.find_first_not_of(" \t", gap)));
    }
    std::stable_sort(words_.begin(), words_.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
}

Said English::phonemize(const std::string& text, const std::vector<std::string>& symbols,
                        const std::vector<std::pair<std::string, std::string>>& own) const {
    // the user's own sounds first, then the dictionary (the last entry of a word wins, as in the other readers)
    auto find = [&](const std::string& word, std::string& units) {
        for (auto& o : own) if (utf8(lowered(wide(o.first))) == word) { units = o.second; return true; }
        auto it = std::upper_bound(words_.begin(), words_.end(), word, [](const std::string& w, const auto& e) { return w < e.first; });
        if (it == words_.begin() || (it - 1)->first != word) return false;
        units = (it - 1)->second;
        return true;
    };
    auto unitsOf = [&](const std::string& word) -> Units {
        std::string low = word;
        for (char& c : low) c = (char)tolower((unsigned char)c);
        while (!low.empty() && low.front() == '\'') low.erase(0, 1);
        while (!low.empty() && low.back() == '\'') low.pop_back();
        std::string found;
        if (find(low, found)) return split(found);
        if (low.size() >= 2 && low.compare(low.size() - 2, 2, "'s") == 0 && find(low.substr(0, low.size() - 2), found)) {
            Units units = split(found);
            if (units.empty()) return units;
            const std::string last = bare(units.back());
            if (last == "S" || last == "Z" || last == "SH" || last == "ZH" || last == "CH" || last == "JH") { units.push_back("IH0"); units.push_back("Z"); }
            else units.push_back(last == "P" || last == "T" || last == "K" || last == "F" || last == "TH" ? "S" : "Z");
            return units;
        }
        std::string letters = low;
        letters.erase(std::remove(letters.begin(), letters.end(), '\''), letters.end());
        bool upper = false, lower = false, vowel = false;
        for (char c : word) { if (c >= 'A' && c <= 'Z') upper = true; if (c >= 'a' && c <= 'z') lower = true; }
        for (char c : letters) if (vowelLetter(c)) vowel = true;
        if ((upper && !lower && letters.size() > 1 && letters.size() <= 5) || (letters.size() > 1 && !vowel)) {
            Units out;
            for (char c : letters) if (c >= 'a' && c <= 'z') for (auto& u : split(kLetters[c - 'a'])) out.push_back(u);
            return out;
        }
        return bySpelling(letters);
    };

    std::map<std::string, int64_t> id;
    for (size_t i = 0; i < symbols.size(); i++) id[symbols[i]] = (int64_t)i;
    Said out;
    std::string last;
    auto add = [&](const std::string& s, int level) {
        auto it = id.find(s);
        if (it == id.end()) return;
        out.ids.push_back(it->second);
        out.stress.push_back(level);
        last = s;
    };
    const auto silent = [&](const std::string& s) {
        return s == "<pad>" || s == "<bos>" || s == "<eos>" || s == "<sp>" || (!s.empty() && kPunctuation.find(wide(s)) != wstring::npos);
    };
    bool sounding = false;
    auto phrase = [&](const wstring& piece) {
        std::string word;
        auto flush = [&] {
            while (!word.empty() && word.front() == '\'') word.erase(0, 1);
            while (!word.empty() && word.back() == '\'') word.pop_back();
            if (word.empty()) return;
            std::vector<std::pair<std::string, int>> phones;
            for (const std::string& unit : unitsOf(word)) {
                const std::string name = bare(unit);
                const char level = stressMarked(unit) ? unit.back() : 0;
                std::vector<std::string> sounds;
                if (name == "AH" && level == '0') sounds = {"ə"};
                else if (kArpabet.count(name)) sounds = kArpabet.at(name);
                for (size_t i = 0; i < sounds.size(); i++) phones.emplace_back(sounds[i], level == '1' && i == 0 ? 1 : 0);
            }
            word.clear();
            if (phones.empty()) return;
            if (!silent(last)) add("<sp>", 0);
            for (auto& p : phones) { add(p.first, p.second); sounding = true; }
        };
        for (wchar_t c : piece) {
            if (std::iswspace(c) || c == L'-' || c == L'/' || c == L'_') flush();
            else if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'\'') word += (char)c;
        }
        flush();
    };

    add("<bos>", 0);
    const wstring clean = normalize(wide(text));
    size_t start = 0;
    for (size_t i = 0; i < clean.size(); i++) {
        const wchar_t c = clean[i];
        if (kPunctuation.find(c) == wstring::npos) continue;
        if (c == L'\'' && i > 0 && i + 1 < clean.size() && isLetter(clean[i - 1]) && isLetter(clean[i + 1])) continue;
        phrase(clean.substr(start, i - start));
        const std::string mark = utf8(wstring(1, c));
        if (last != mark) add(mark, 0);
        start = i + 1;
    }
    phrase(clean.substr(start));
    add("<eos>", 0);
    return sounding ? out : Said();
}

}  // namespace tts
