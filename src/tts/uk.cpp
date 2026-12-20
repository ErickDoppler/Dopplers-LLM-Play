// Ukrainian text -> the sound symbols of the Ukrainian voice: the rules of liltts.ukrainian and the dictionary of
// liltts.stress_lite, after web/uk-frontend.js of liltts by skypro1111 (Apache-2.0). It must give what that reader gives,
// because the model was trained on it.
#include "tts/text.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include "tts/uk_tables.h"

namespace tts {
namespace {

using std::wstring;
using std::wregex;

const wchar_t kAcute = 0x301, kStress = 0x2c8;

// ---------- numbers (num2words, lang_UK) ----------
const wstring& numeral(const std::map<int, wstring>& t, int k) {
    auto it = t.find(k);
    if (it == t.end()) throw std::range_error("no numeral");
    return it->second;
}
const std::vector<wstring>& numerals(const std::map<int, std::vector<wstring>>& t, int k) {
    auto it = t.find(k);
    if (it == t.end()) throw std::range_error("no numeral");
    return it->second;
}
std::vector<int> triples(const wstring& number) {
    std::vector<int> parts;
    size_t first = number.size() % 3 ? number.size() % 3 : 3;
    parts.push_back(std::stoi(number.substr(0, first)));
    for (size_t i = first; i < number.size(); i += 3) parts.push_back(std::stoi(number.substr(i, 3)));
    return parts;
}
int pluralIndex(int n) { return n % 100 < 10 || n % 100 > 20 ? (n % 10 == 1 ? 0 : n % 10 > 1 && n % 10 < 5 ? 1 : 2) : 2; }
void append(wstring& out, const wstring& word) { if (!out.empty()) out += L' '; out += word; }
wstring intWords(const std::vector<int>& parts, bool feminine) {
    if (std::all_of(parts.begin(), parts.end(), [](int x) { return x == 0; })) return kZero;
    wstring words;
    int i = (int)parts.size();
    for (int x : parts) {
        i--;
        if (x == 0) continue;
        const int n1 = x % 10, n2 = x / 10 % 10, n3 = x / 100;
        if (n3 > 0) append(words, numeral(kHundreds, n3));
        if (n2 > 1) append(words, numeral(kTwenties, n2));
        if (n2 == 1) append(words, numeral(kTens, n1));
        else if (n1 > 0) append(words, numeral(i == 1 || (feminine && i == 0) ? kOnesFeminine : kOnes, n1));
        if (i > 0) append(words, numerals(kThousands, i)[(size_t)pluralIndex(x)]);
    }
    return words;
}
wstring ordinalWords(const wstring& number) {
    std::vector<int> parts = triples(number);
    int level = 0;
    while (parts.back() == 0) {
        level++;
        parts.pop_back();
        if (parts.empty()) throw std::range_error("no ordinal of zero");
    }
    const int last = parts.back();
    wstring words;
    if (parts.size() > 1) {
        std::vector<int> head(parts.begin(), parts.end() - 1);
        head.insert(head.end(), (size_t)level + 1, 0);
        append(words, intWords(head, false));
    }
    const int n1 = last % 10, n2 = last / 10 % 10, n3 = last / 100, two = n2 * 10 + n1;
    const size_t side = level == 0 ? 0 : 1;
    if (two == 0) append(words, numerals(kHundredsOrdinals, n3)[side]);
    else if (!(side == 1 && last == 1)) {               // "one thousandth" is just "thousandth"
        std::vector<std::vector<wstring>> tail;
        if (two < 20) tail = {numerals(kOnesOrdinals, two)};
        else if (two % 10 == 0) tail = {numerals(kTwentiesOrdinals, n2)};
        else tail = {side == 0 ? std::vector<wstring>{numeral(kTwenties, n2)} : numerals(kTwentiesOrdinals, n2), numerals(kOnesOrdinals, n1)};
        if (side == 0) {
            if (n3 > 0) append(words, numeral(kHundreds, n3));
            for (auto& item : tail) append(words, item[0]);
        } else {
            wstring joined = n3 > 0 ? numerals(kHundredsOrdinals, n3)[1] : L"";
            for (auto& item : tail) joined += item.at(1);
            append(words, joined);
        }
    }
    if (last == 1 && level > 0 && !words.empty()) words += L' ';
    if (level > 0) words += numeral(kPrefixesOrdinal, level);
    return words;
}
bool endsWith(const wstring& s, const wchar_t* e) { const size_t n = wcslen(e); return s.size() >= n && s.compare(s.size() - n, n, e) == 0; }
wstring declined(const wstring& number, const wstring& grammatical, const wstring& gender) {
    wstring words = collapse(ordinalWords(number));
    const std::map<wstring, wstring>* table = endsWith(words, L"\u0456\u0439") ? &kSoft : endsWith(words, L"\u0438\u0439") ? &kHard : nullptr;
    if (!table) return words;
    auto it = table->find(grammatical + L" " + gender);
    if (it == table->end()) it = table->find(L"nominative masculine");
    return words.substr(0, words.size() - 2) + it->second;
}
// a run of digits; what cannot be said (zero as an ordinal, a number too long) is read digit by digit
wstring numberWords(const wstring& raw, bool asOrdinal = false, const wstring& grammatical = L"nominative",
                    const wstring& gender = L"masculine") {
    size_t lead = 0;
    while (lead + 1 < raw.size() && raw[lead] == L'0') lead++;
    const wstring number = raw.substr(lead);
    try {
        if (asOrdinal) return declined(number, grammatical, gender);
        return intWords(triples(number), gender == L"feminine");
    } catch (const std::range_error&) {
        wstring out;
        for (wchar_t d : raw) append(out, intWords({d - L'0'}, false));
        return out;
    }
}
int pluralForm(const wstring& raw) {
    const int n = std::stoi(raw.size() > 2 ? raw.substr(raw.size() - 2) : raw);
    if (n >= 11 && n <= 14) return 2;
    return n % 10 == 1 ? 0 : n % 10 >= 2 && n % 10 <= 4 ? 1 : 2;
}

// ---------- normalisation ----------
#define CYRILLIC L"[\u0410-\u042f\u0430-\u044f\u0406\u0456\u0407\u0457\u0404\u0454\u0490\u0491\u02c8]"
#define SPACE L"[ \\t\\n\\r\\f\\v\u00a0\u2000-\u200a\u202f\u3000]"

bool wordBefore(const wstring& text, size_t at) { return at > 0 && isWordChar(text[at - 1]); }
bool wordAt(const wstring& text, size_t at) { return at < text.size() && isWordChar(text[at]); }

wstring abbreviations(const wstring& text) {
    static const std::vector<std::pair<wstring, wstring>> sorted = [] {
        auto v = kAbbreviations;
        std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
        return v;
    }();
    const wstring low = lowered(text);
    wstring out;
    for (size_t i = 0; i < text.size();) {
        const std::pair<wstring, wstring>* hit = nullptr;
        if (i == 0 || (!isWordChar(text[i - 1]) && text[i - 1] != L'\''))
            for (auto& a : sorted)
                if (low.compare(i, a.first.size(), a.first) == 0 && !wordAt(text, i + a.first.size())) { hit = &a; break; }
        if (hit) { out += hit->second; i += hit->first.size(); }
        else out += text[i++];
    }
    return out;
}

wstring latinWord(const wstring& word) {
    wstring out;
    if (word == uppered(word) && word.size() <= 5) {    // an acronym is spelled
        for (size_t i = 0; i < word.size(); i++) {
            auto it = kLatinNames.find(lowered(wstring(1, word[i])));
            if (i) out += L' ';
            if (it != kLatinNames.end()) out += it->second;
        }
        return out;
    }
    const wstring low = lowered(word);
    for (size_t i = 0; i < low.size();) {
        auto pair = i + 1 < low.size() ? kLatinPairs.find(low.substr(i, 2)) : kLatinPairs.end();
        if (pair != kLatinPairs.end()) { out += pair->second; i += 2; }
        else { auto one = kLatin.find(low.substr(i, 1)); if (one != kLatin.end()) out += one->second; i += 1; }
    }
    return out;
}

wstring without(wstring s, wchar_t c) { s.erase(std::remove(s.begin(), s.end(), c), s.end()); return s; }

wstring normalizeText(const wstring& in, const std::function<wstring(const wstring&)>& restoreWord) {
    wstring text = nfd(in);
    wstring mapped;
    for (wchar_t c : text) {
        auto it = kQuotes.find(wstring(1, c));
        if (it != kQuotes.end()) mapped += it->second;
        else mapped += c;
    }
    std::replace(mapped.begin(), mapped.end(), kAcute, kStress);
    text.clear();
    for (wchar_t c : nfc(mapped)) if (c < 0x300 || c > 0x36f) text += c;
    static const wregex dots(L"\\.{3,}"), dash(L"-{2,}|" SPACE L"-" SPACE L"|^-" SPACE);
    text = std::regex_replace(std::regex_replace(text, dots, L"\u2026"), dash, L"\u2014");
    text = replaced(replaced(replaced(replaced(text, L"\u2116", L" \u043d\u043e\u043c\u0435\u0440 "), L"\u00a7",
                    L" \u043f\u0430\u0440\u0430\u0433\u0440\u0430\u0444 "), L"&", L" \u0456 "), L"+", L" \u043f\u043b\u044e\u0441 ");
    text = abbreviations(text);

    static const wregex clock(L"([0-9]{1,2}):([0-9]{2})");
    wstring before = text;
    text = rewrite(before, clock, [&](const std::wsmatch& m, size_t at, wstring& put) {
        if (wordBefore(before, at) || wordAt(before, at + m.length(0))) return false;
        put = L" " + numberWords(m.str(1), false, L"nominative", L"feminine") + L" " +
              (m.str(2) != L"00" ? numberWords(m.str(2), false, L"nominative", L"feminine") : wstring(L"\u043d\u0443\u043b\u044c \u043d\u0443\u043b\u044c")) + L" ";
        return true;
    });
    static const wregex years(L"([0-9]{1,4})" SPACE L"+(\u0440\u0456\u043a|\u0440\u043e\u043a\u0443|\u0440\u043e\u0446\u0456|\u0440\u043e\u043a\u043e\u043c|\u0440\u0440?\\.)");
    before = text;
    text = rewrite(before, years, [&](const std::wsmatch& m, size_t at, wstring& put) {
        if (wordBefore(before, at) || wordAt(before, at + m.length(0))) return false;
        const wstring word = m.str(2);
        auto it = kYearCases.find(word);
        put = L" " + numberWords(m.str(1), true, it != kYearCases.end() ? it->second : L"genitive", L"masculine") + L" " +
              (word.back() == L'.' ? wstring(L"\u0440\u043e\u043a\u0443") : word);
        return true;
    });
#define WORD L"[A-Za-z0-9_\u0400-\u04ff]"
    static const wregex number(
        L"([0-9]{1,3}(?:[ \u00a0][0-9]{3})+|[0-9]+)(?:[.,]([0-9]+))?"
        L"(?:-([\u0430-\u044f\u0456\u0457\u0454\u0491\u0410-\u042f\u0406\u0407\u0404\u0490]{1,3})(?!" WORD L"))?"
        SPACE L"?(%|\\$|\u20ac|\u20b4|\u00b0|[\u0433\u0413][\u0440\u0420][\u043d\u041d](?!" WORD L"))?");
    before = text;
    text = rewrite(before, number, [&](const std::wsmatch& m, size_t, wstring& put) {
        const wstring whole = without(without(m.str(1), L' '), 0xa0);
        if (m[3].matched) {
            auto it = kOrdinalEndings.find(lowered(m.str(3)));
            const wstring grammatical = it != kOrdinalEndings.end() ? it->second.first : L"nominative";
            const wstring gender = it != kOrdinalEndings.end() ? it->second.second : L"masculine";
            put = L" " + numberWords(whole, true, grammatical, gender) + L" ";
            return true;
        }
        if (m[2].matched) {
            put = L" " + numberWords(whole, false, L"nominative", L"feminine") + L" \u043a\u043e\u043c\u0430 " +
                  numberWords(m.str(2), false, L"nominative", L"feminine");
            if (m[4].matched) put += L" " + kUnits.at(lowered(m.str(4))).forms[1];
            put += L" ";
            return true;
        }
        if (m[4].matched) {
            const Unit& unit = kUnits.at(lowered(m.str(4)));
            put = L" " + numberWords(whole, false, L"nominative", unit.gender) + L" " + unit.forms[(size_t)pluralForm(whole)] + L" ";
            return true;
        }
        put = L" " + numberWords(whole) + L" ";
        return true;
    });
    static const wregex latin(L"[A-Za-z]+"), cyrillic(CYRILLIC L"+(?:'" CYRILLIC L"+)*"), space(SPACE L"+([,.?!;:\u2026)])");
    text = rewrite(text, latin, [](const std::wsmatch& m, size_t, wstring& put) { put = latinWord(m.str(0)); return true; });
    text = rewrite(text, cyrillic, [&](const std::wsmatch& m, size_t, wstring& put) { put = restoreWord(m.str(0)); return true; });
    return collapse(std::regex_replace(text, space, L"$1"));
}

// ---------- letters to phones ----------
struct Rules {
    std::vector<std::pair<wregex, wstring>> orthographic, voicing;
    wregex afterVowel, stresses, softI, softJ, stst, softDental, dentalTs, dentalDz, softTs, softDz, softs, codaV, roundV,
        startV, lastSoft, unit;
    Rules() {
        for (auto& o : kOrthographic) orthographic.emplace_back(wregex(o.first), o.second);
        for (auto& v : kVoicing) voicing.emplace_back(wregex(v.first + L"(" + kVoicedObstruentClass + L"+)"), v.second + L"$1");
        const wstring hard = L"(?![\u02b2\u02c8\u02d0])([^\u02b2\u02c8\u02d0!\u0361\u032f])";   // a letter that is not a mark
        afterVowel = wregex(L"(" + kVowelClass + L")\u02c8");
        stresses = wregex(L"\u02c8+");
        softI = wregex(L"(" + kPalatalizableClass + L")(\u02d0?)(\u02c8?)i");
        softJ = wregex(L"(" + kPalatalizableClass + L")(\u02d0?)j");
        stst = wregex(L"st\u0361s\u02b2\u02d0?");
        softDental = wregex(L"([tdsznl])" + hard + L"\u02b2");
        dentalTs = wregex(L"([tdsznl])t\u0361s\u02b2");
        dentalDz = wregex(L"([tdsznl])d\u0361z\u02b2");
        softTs = wregex(L"t\u0361s" + hard + L"\u02b2");
        softDz = wregex(L"d\u0361z" + hard + L"\u02b2");
        softs = wregex(L"\u02b2\u02b2+");
        codaV = wregex(L"(" + kVowelClass + L")\u028b(?=[bdz\u0292\u0261\u0266mnlrpftskx\u0283\u028bjt]|$|!)");
        roundV = wregex(L"(^|[^\u0251\u025bi\u026au\u0254\u032f])\u028b(\u02c8?[\u0254u])");
        startV = wregex(L"^\u028b(?=[ptkfs\u0283x])");
        lastSoft = wregex(L"\u02b2?\u02d0\u02b2");
        unit = wregex(L"\u02c8|(?:[td]\u0361[sz\u0283\u0292]|[a-z\u0251\u025b\u026a\u0254\u028a\u0250\u028b\u0266\u0261\u0283\u0292\u028d])[\u02b2\u02d0\u032f]*");
    }
};
const Rules& rules() { static const Rules r; return r; }

wstring wordIpa(const wstring& word) {
    const Rules& r = rules();
    wstring p = word;
    for (auto& o : r.orthographic) p = std::regex_replace(p, o.first, o.second);
    std::replace(p.begin(), p.end(), L'\'', L'!');
    for (auto& table : kChars)
        for (auto& kv : table) p = replaced(p, kv.first, kv.second);
    p = std::regex_replace(std::regex_replace(p, r.afterVowel, L"\u02c8$1"), r.stresses, L"\u02c8");
    p = std::regex_replace(std::regex_replace(p, r.softI, L"$1\u02b2$2$3i"), r.softJ, L"$1\u02b2$2");
    p = std::regex_replace(replaced(p, L"\u02b2\u02d0j", L"\u02b2\u02d0"), r.stst, L"s\u02b2t\u0361s\u02b2");
    for (;;) {                                          // regressive voicing assimilation
        const wstring previous = p;
        for (auto& v : r.voicing) p = std::regex_replace(p, v.first, v.second);
        if (p == previous) break;
    }
    std::replace(p.begin(), p.end(), L'v', (wchar_t)0x28b);
    p = std::regex_replace(p, r.softDental, L"$1\u02b2$2\u02b2");                // soft dentals before soft consonants
    p = std::regex_replace(std::regex_replace(p, r.dentalTs, L"$1\u02b2t\u0361s\u02b2"), r.dentalDz, L"$1\u02b2d\u0361z\u02b2");
    p = std::regex_replace(std::regex_replace(p, r.softTs, L"t\u0361s\u02b2$1\u02b2"), r.softDz, L"d\u0361z\u02b2$1\u02b2");
    p = replaced(replaced(p, L"d\u0361zt\u0361s\u02b2", L"d\u0361z\u02b2t\u0361s\u02b2"), L"t\u0361sd\u0361z\u02b2", L"t\u0361s\u02b2d\u0361z\u02b2");
    // hushing before hissing, hissing before hushing
    p = replaced(p, L"\u0292t\u0361s\u02b2", L"z\u02b2t\u0361s\u02b2");
    p = replaced(p, L"t\u0361\u0283t\u0361s\u02b2", L"t\u0361s\u02b2\u02d0");
    p = replaced(p, L"\u0283t\u0361s\u02b2", L"s\u02b2t\u0361s\u02b2");
    p = replaced(p, L"\u0283s\u02b2", L"s\u02b2\u02d0");
    p = replaced(replaced(p, L"z\u0292", L"\u0292\u02d0"), L"s\u0283", L"\u0283\u02d0");
    p = replaced(replaced(p, L"zt\u0361s", L"\u0292t\u0361s"), L"zd\u0361\u0292", L"\u0292d\u0361\u0292");
    p = std::regex_replace(p, r.softs, L"\u02b2");
    // /v/: [u̯] in a coda, [w] before /o, u/
    p = std::regex_replace(std::regex_replace(p, r.codaV, L"$1u\u032f"), r.roundV, L"$1w$2");
    p = std::regex_replace(p, r.startV, L"\u028d");
    return std::regex_replace(without(p, L'!'), r.lastSoft, L"\u02b2\u02d0");
}

using Phones = std::vector<std::pair<wstring, int>>;

bool isVowel(const wstring& s) { return std::find(kVowels.begin(), kVowels.end(), s) != kVowels.end(); }

Phones wordPhones(const wstring& word) {
    static const std::set<wstring> clitics(kClitics.begin(), kClitics.end());
    Phones phones;
    bool stressed = false;
    const wstring ipa = wordIpa(word);
    for (std::wsregex_iterator it(ipa.begin(), ipa.end(), rules().unit), end; it != end; ++it) {
        const wstring found = it->str(0);
        if (found == wstring(1, kStress)) { stressed = true; continue; }
        wstring unit = without(without(without(found, 0x2b2), 0x2d0), 0x32f);
        for (wchar_t mark : {(wchar_t)0x2b2, (wchar_t)0x2d0, (wchar_t)0x32f}) if (found.find(mark) != wstring::npos) unit += mark;
        int level = 0;
        if (isVowel(unit) && stressed) { level = 1; stressed = false; }
        phones.emplace_back(unit, level);
    }
    int vowels = 0, at = -1, marked = 0;
    for (size_t i = 0; i < phones.size(); i++) {
        if (isVowel(phones[i].first)) { vowels++; at = (int)i; }
        marked |= phones[i].second;
    }
    if (vowels == 1 && !marked && !clitics.count(without(word, kStress))) phones[(size_t)at].second = 1;
    return phones;
}

wstring trimApostrophes(wstring s) {
    while (!s.empty() && s.front() == L'\'') s.erase(0, 1);
    while (!s.empty() && s.back() == L'\'') s.pop_back();
    return s;
}

std::vector<Phones> phraseWords(const wstring& piece) {
    std::vector<Phones> words;
    const wstring low = lowered(piece) + L" ";
    wstring raw;
    for (wchar_t c : low) {
        if (c != L' ' && c != L'-' && c != L'\t' && c != L'\n' && c != 0xa0) { raw += c; continue; }
        wstring word;
        for (wchar_t ch : raw) if (ch == kStress || kLetters.find(ch) != wstring::npos) word += ch;
        raw.clear();
        word = trimApostrophes(word);
        if (trimApostrophes(without(word, kStress)).empty()) continue;
        const size_t first = word.find(kStress);        // one mark per word: the first is kept
        if (first != wstring::npos) word = word.substr(0, first + 1) + without(word.substr(first + 1), kStress);
        const wstring letters = without(without(word, kStress), L'\'');
        if (word.find_first_of(kVowelLetters) == wstring::npos && letters.size() > 1) {      // DTP and the like: spelled
            for (wchar_t ch : word) {
                auto it = kCyrillicNames.find(wstring(1, ch));
                if (it != kCyrillicNames.end()) words.push_back(wordPhones(it->second));
            }
            continue;
        }
        Phones phones = wordPhones(word);
        if (!phones.empty()) words.push_back(std::move(phones));
    }
    return words;
}

// str.title() and str.capitalize() of Python
wstring titled(const wstring& word) {
    wstring out;
    bool inside = false;
    for (wchar_t c : word) {
        out += inside ? lowered(wstring(1, c)) : uppered(wstring(1, c));
        inside = lowered(wstring(1, c)) != uppered(wstring(1, c));
    }
    return out;
}
wstring capitalized(const wstring& word) { return word.empty() ? word : uppered(word.substr(0, 1)) + lowered(word.substr(1)); }

bool stressedWord(const Ukrainian& uk, const wstring& word, wstring& out) {
    std::vector<int> positions;
    bool known = uk.lookup(word, positions);
    if (!known) {
        std::vector<wstring> candidates = {lowered(word), titled(word), capitalized(word)};
        wstring plain = word;
        for (wchar_t& c : plain) if (c == 0x2019 || c == 0x2bc || c == L'`') c = L'\'';
        if (plain != word) candidates.insert(candidates.end(), {plain, lowered(plain), titled(plain), capitalized(plain)});
        for (auto& c : candidates)
            if (c != word && uk.lookup(c, positions)) { known = true; break; }
    }
    if (!known) return false;
    out = word;
    std::sort(positions.rbegin(), positions.rend());
    for (int p : positions) if (p >= 0 && (size_t)p <= out.size()) out.insert(out.begin() + p, kStress);
    return true;
}

wstring autoStress(const Ukrainian& uk, const wstring& text) {
    if (!uk.loaded()) return text;
    auto letter = [](wchar_t c) { return c == kStress || isLetter(c); };
    auto joint = [](wchar_t c) { return c == L'\'' || c == 0x2019 || c == 0x2bc || c == L'`' || c == L'-'; };
    wstring out;
    for (size_t i = 0; i < text.size();) {
        if (!letter(text[i])) { out += text[i++]; continue; }
        size_t j = i + 1;
        while (j < text.size() && (letter(text[j]) || (joint(text[j]) && j + 1 < text.size() && letter(text[j + 1])))) j++;
        const wstring word = text.substr(i, j - i);
        i = j;
        wstring marked;
        if (stressedWord(uk, word, marked)) { out += marked; continue; }
        if (word.find(L'-') == wstring::npos) { out += word; continue; }
        size_t from = 0;                                // an ad-hoc compound: its parts one by one
        for (;;) {
            const size_t to = word.find(L'-', from);
            const wstring part = word.substr(from, to == wstring::npos ? wstring::npos : to - from);
            out += stressedWord(uk, part, marked) ? marked : part;
            if (to == wstring::npos) break;
            out += L'-';
            from = to + 1;
        }
    }
    return out;
}

std::vector<wstring> spaced(const wstring& s) {
    std::vector<wstring> out;
    const wstring c = collapse(s);
    size_t at = 0;
    while (at < c.size()) {
        const size_t end = std::min(c.find(L' ', at), c.size());
        out.push_back(c.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

wstring stressText(const Ukrainian& uk, const wstring& text) {
    const wstring plain = without(text, kStress);
    if (plain == text) return autoStress(uk, text);
    const std::vector<wstring> given = spaced(text), filled = spaced(autoStress(uk, plain));
    if (given.size() != filled.size()) return text;     // keep the given marks, fill the words without one
    wstring out;
    for (size_t i = 0; i < given.size(); i++) {
        if (i) out += L' ';
        out += given[i].find(kStress) != wstring::npos || given[i] != without(filled[i], kStress) ? given[i] : filled[i];
    }
    return out;
}

}  // namespace

// ---------- the stress dictionary ----------
bool Ukrainian::dictionary(std::string data, std::string& err) {
    const std::string magic = "TVSTRESS1";
    auto u32 = [&](size_t at) { uint32_t v = 0; if (at + 4 <= data.size()) memcpy(&v, data.data() + at, 4); return v; };
    if (data.size() < magic.size() + 12 || data.compare(0, magic.size(), magic) != 0) { err = "not a packed stress dictionary"; return false; }
    size_t at = magic.size();
    const uint32_t blocks = u32(at + 4), indexSize = u32(at + 8);
    at += 12;
    first_.clear();
    offsets_.clear();
    for (const size_t end = at + indexSize; at < end && at < data.size();) {
        first_.push_back(at + 1);
        at += 1 + (uint8_t)data[at];
    }
    if (first_.size() != blocks || at + 4ull * blocks > data.size()) { err = "the stress dictionary is damaged"; return false; }
    for (uint32_t b = 0; b < blocks; b++) offsets_.push_back(u32(at + 4 * b));
    start_ = at + 4ull * blocks;
    offsets_.push_back(data.size() - start_);
    data_ = std::move(data);
    return true;
}

bool Ukrainian::lookup(const std::wstring& word, std::vector<int>& positions) const {
    const std::string key = utf8(word);
    const uint8_t* data = (const uint8_t*)data_.data();
    size_t low = 0, high = first_.size();               // the last block whose first form is not after the key
    while (low < high) {
        const size_t middle = (low + high) / 2, at = first_[middle], size = data[at - 1];
        int order = memcmp(key.data(), data + at, std::min(size, key.size()));
        if (!order) order = (int)key.size() - (int)size;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    if (low == 0) return false;
    uint8_t current[512];
    size_t at = start_ + offsets_[low - 1];
    const size_t end = std::min(start_ + offsets_[low], data_.size());
    while (at + 2 < end) {
        const size_t shared = data[at], size = data[at + 1];
        if (at + 2 + size >= end) return false;
        memcpy(current + shared, data + at + 2, size);
        const size_t length = shared + size;
        at += 2 + size;
        const size_t count = data[at];
        if (at + 1 + count > end) return false;
        int order = memcmp(current, key.data(), std::min(length, key.size()));
        if (!order) order = (int)length - (int)key.size();
        if (order == 0) { positions.assign(data + at + 1, data + at + 1 + count); return true; }
        if (order > 0) return false;
        at += 1 + count;
    }
    return false;
}

Said Ukrainian::phonemize(const std::string& utf) const {
    static const std::vector<wstring> symbols = [] {
        std::vector<wstring> all = kSpecials;
        all.insert(all.end(), kPunctuation.begin(), kPunctuation.end());
        all.insert(all.end(), kConsonants.begin(), kConsonants.end());
        all.insert(all.end(), kVowels.begin(), kVowels.end());
        return all;
    }();
    static const std::map<wstring, int64_t> ids = [] {
        std::map<wstring, int64_t> m;
        for (size_t i = 0; i < symbols.size(); i++) m[symbols[i]] = (int64_t)i;
        return m;
    }();
    static const std::set<wstring> phonesSet = [] {
        std::set<wstring> s(kConsonants.begin(), kConsonants.end());
        s.insert(kVowels.begin(), kVowels.end());
        return s;
    }();

    auto restore = [this](const wstring& word) -> wstring {          // a missing apostrophe, where only one place fits
        const wstring lower = without(lowered(word), kStress);
        std::vector<int> ignored;
        if (!loaded() || lower.find(L'\'') != wstring::npos || lookup(lower, ignored)) return word;
        std::vector<size_t> found;
        for (size_t i = 1; i < lower.size(); i++)
            if (kIotated.find(lower[i]) != wstring::npos && kConsonantLetters.find(lower[i - 1]) != wstring::npos &&
                lookup(lower.substr(0, i) + L"'" + lower.substr(i), ignored)) found.push_back(i);
        if (found.size() != 1) return word;
        long letters = -1;
        size_t at = 0;
        for (; at < word.size(); at++)
            if (word[at] != kStress && ++letters == (long)found[0]) break;
        return word.substr(0, at) + L"'" + word.substr(at);
    };

    wstring text = wide(utf);
    if (collapse(text).empty()) return Said();
    text = stressText(*this, normalizeText(text, restore));

    Said out;
    bool sounds = false, heard = false;
    wstring last;
    auto append_ = [&](const wstring& symbol, int level, bool sounding) {
        out.ids.push_back(ids.at(symbol));
        out.stress.push_back(level);
        last = symbol;
        sounds = sounding;
        heard = heard || sounding;
    };
    const std::set<wstring> punctuation(kPunctuation.begin(), kPunctuation.end());
    auto words = [&](const wstring& piece) {
        const wstring clean = collapse(piece);
        if (clean.empty()) return;
        for (const Phones& word : phraseWords(clean)) {
            if (sounds) append_(L"<sp>", 0, false);
            for (auto& phone : word) {
                wstring symbol = phone.first;
                if (!phonesSet.count(symbol)) {                  // the nearest sound of the inventory
                    const wstring shortened = without(symbol, 0x2d0);
                    wstring found;
                    for (const wstring& c : {shortened, without(symbol, 0x2b2), without(shortened, 0x2b2), without(symbol, 0x32f)})
                        if (ids.count(c)) { found = c; break; }
                    symbol = found;
                }
                if (symbol.empty()) append_(L"<unk>", 0, true);
                else append_(symbol, isVowel(symbol) ? phone.second : 0, phonesSet.count(symbol) > 0);
            }
        }
    };
    append_(L"<bos>", 0, false);
    size_t start = 0;
    for (size_t i = 0; i < text.size(); i++) {
        const wstring c(1, text[i]);
        if (!punctuation.count(c)) continue;
        if (c == L"'" && i > 0 && i + 1 < text.size()) {          // an apostrophe inside a word belongs to its spelling
            const wchar_t before = text[i - 1], after = text[i + 1];
            if ((isLetter(before) && (isLetter(after) || after == kStress)) || (before == kStress && isLetter(after))) continue;
        }
        words(text.substr(start, i - start));
        if (last != c) append_(c, 0, false);
        start = i + 1;
    }
    words(text.substr(start));
    append_(L"<eos>", 0, false);
    return heard ? out : Said();
}

}  // namespace tts
