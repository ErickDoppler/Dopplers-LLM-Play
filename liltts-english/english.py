# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Erick Doppler
"""English text -> the sound symbols of liltts.

Installed into a copy of liltts by install.py. Words are looked up in the CMU Pronouncing
Dictionary (cmudict.dict beside this file, or the path in LILTTS_CMUDICT); numbers and common abbreviations are written out first;
words the dictionary lacks are read by simple spelling rules.

The Ukrainian sounds keep their places in the symbol table, so a model trained on Ukrainian can be
continued: sounds the two languages share are reused and the English-only ones are added at the end.
"""

import os
import re
import unicodedata

# Appended after the Ukrainian symbols. The order is frozen: trained tables are indexed by it.
NEW_CONSONANTS = ("θ", "ð", "ŋ", "h", "ɹ", "v")
# A diphthong is one symbol, as the recogniser hears it.
NEW_VOWELS = ("æ", "ʌ", "ə", "ʊ", "ɝ", "eɪ", "oʊ", "aɪ", "aʊ", "ɔɪ")
NEW_SYMBOLS = NEW_CONSONANTS + NEW_VOWELS
VOICELESS = ("θ", "h")
FRICATIVES = ("θ",)

# Symbol -> label of the recogniser facebook/wav2vec2-lv-60-espeak-cv-ft, for English recordings.
LABELS = {
    "p": "p", "b": "b", "t": "t", "d": "d", "k": "k", "ɡ": "ɡ", "f": "f", "v": "v", "θ": "θ", "ð": "ð",
    "s": "s", "z": "z", "ʃ": "ʃ", "ʒ": "ʒ", "h": "h", "t͡ʃ": "tʃ", "d͡ʒ": "dʒ", "m": "m", "n": "n",
    "ŋ": "ŋ", "l": "l", "ɹ": "ɹ", "w": "w", "j": "j", "i": "iː", "ɪ": "ɪ", "ɛ": "ɛ", "æ": "æ", "ɑ": "ɑː",
    "ʌ": "ʌ", "ɔ": "ɔː", "ʊ": "ʊ", "u": "uː", "ɝ": "ɚ", "ə": "ə", "eɪ": "eɪ", "oʊ": "oʊ", "aɪ": "aɪ",
    "aʊ": "aʊ", "ɔɪ": "ɔɪ",
}

# ARPAbet of the dictionary -> symbols.
ARPABET = {
    "AA": ("ɑ",), "AE": ("æ",), "AH": ("ʌ",), "AO": ("ɔ",), "AW": ("aʊ",), "AY": ("aɪ",), "B": ("b",),
    "CH": ("t͡ʃ",), "D": ("d",), "DH": ("ð",), "EH": ("ɛ",), "ER": ("ɝ",), "EY": ("eɪ",), "F": ("f",),
    "G": ("ɡ",), "HH": ("h",), "IH": ("ɪ",), "IY": ("i",), "JH": ("d͡ʒ",), "K": ("k",), "L": ("l",),
    "M": ("m",), "N": ("n",), "NG": ("ŋ",), "OW": ("oʊ",), "OY": ("ɔɪ",), "P": ("p",), "R": ("ɹ",),
    "S": ("s",), "SH": ("ʃ",), "T": ("t",), "TH": ("θ",), "UH": ("ʊ",), "UW": ("u",), "V": ("v",),
    "W": ("w",), "Y": ("j",), "Z": ("z",), "ZH": ("ʒ",),
}

_ABBREVIATIONS = {"mr": "mister", "mrs": "missus", "ms": "miz", "dr": "doctor", "st": "saint", "mt": "mount",
                  "jr": "junior", "sr": "senior", "prof": "professor", "capt": "captain", "col": "colonel",
                  "gen": "general", "lt": "lieutenant", "sgt": "sergeant", "rev": "reverend", "vs": "versus",
                  "etc": "et cetera", "e.g": "for example", "i.e": "that is"}
_ABBREVIATION_RE = re.compile(r"\b(" + "|".join(re.escape(k) for k in sorted(_ABBREVIATIONS, key=len, reverse=True))
                              + r")\.", re.IGNORECASE)
_QUOTES = str.maketrans({"‘": "'", "’": "'", "`": "'", "ʼ": "'", "“": '"', "”": '"', "„": '"', "«": '"', "»": '"',
                         "–": "—", "―": "—", "‑": "-", "[": "(", "{": "(", "]": ")", "}": ")"})
_NUMBER = r"\d+(?:,\d{3})*"

_dictionary = None


def dictionary():
    """{word: [ARPAbet units]} from LILTTS_CMUDICT, first pronunciation of each word."""
    global _dictionary
    if _dictionary is None:
        path = os.environ.get("LILTTS_CMUDICT") or os.path.join(os.path.dirname(os.path.abspath(__file__)), "cmudict.dict")
        words = {}
        if os.path.isfile(path):
            with open(path, encoding="utf-8") as handle:
                for line in handle:
                    parts = line.split("#", 1)[0].split()
                    if len(parts) > 1 and not line.startswith(";;;") and "(" not in parts[0]:
                        words[parts[0].lower()] = parts[1:]
        _dictionary = words
    return _dictionary


def _say(number, to="cardinal"):
    from num2words import num2words

    return " " + num2words(number, lang="en", to=to).replace(",", "") + " "


def _whole(digits):
    return int(digits.replace(",", ""))


def _money(match):
    unit = {"$": ("dollar", "cent"), "£": ("pound", "penny"), "€": ("euro", "cent")}[match.group(1)]
    whole = _whole(match.group(2))
    text = _say(whole) + unit[0] + ("" if whole == 1 else "s")
    if match.group(3):
        part = int(match.group(3).ljust(2, "0"))
        text += " and " + _say(part) + (unit[1] if part == 1 else ("pence" if unit[1] == "penny" else unit[1] + "s"))
    return text


def _time(match):
    hour, minute = int(match.group(1)), int(match.group(2))
    if minute == 0:
        return _say(hour) + ("o'clock" if hour <= 12 else "hundred")
    return _say(hour) + ("oh " if minute < 10 else "") + _say(minute)


def normalize(text):
    """Text with numbers, signs and abbreviations written out in words."""
    text = unicodedata.normalize("NFC", text.translate(_QUOTES))
    text = re.sub(r"\.{3,}", "…", text)
    text = re.sub(r"-{2,}|\s-\s|^-\s", "—", text)
    text = _ABBREVIATION_RE.sub(lambda m: _ABBREVIATIONS[m.group(1).lower()], text)
    text = text.replace("&", " and ").replace("@", " at ").replace("+", " plus ").replace("=", " equals ")
    text = re.sub(r"([$£€])(" + _NUMBER + r")(?:\.(\d{1,2}))?", _money, text)
    text = re.sub(r"\b(\d{1,2}):(\d{2})\b", _time, text)
    text = re.sub(r"(" + _NUMBER + r")\s*%", lambda m: _say(_whole(m.group(1))) + "percent", text)
    text = re.sub(r"(" + _NUMBER + r")(st|nd|rd|th)\b", lambda m: _say(_whole(m.group(1)), "ordinal"), text)
    text = re.sub(r"\b(1[1-9]\d\d|20\d\d)\b(?![.,]\d)", lambda m: _say(int(m.group(1)), "year"), text)
    text = re.sub(r"(" + _NUMBER + r")\.(\d+)",
                  lambda m: _say(_whole(m.group(1))) + "point " + " ".join(_say(int(d)) for d in m.group(2)), text)
    text = re.sub(_NUMBER, lambda m: _say(_whole(m.group(0))), text)
    text = "".join(c for c in unicodedata.normalize("NFD", text) if not unicodedata.combining(c))    # café -> cafe
    text = re.sub(r"\s+([,.?!;:…)])", r"\1", text)
    return re.sub(r"\s+", " ", text).strip()


# Spelling rules for unknown words, longest first.
_SPELLINGS = (
    ("tion", "SH AH0 N"), ("sion", "ZH AH0 N"), ("igh", "AY"), ("tch", "CH"), ("dge", "JH"), ("th", "TH"),
    ("sh", "SH"), ("ch", "CH"), ("ph", "F"), ("wh", "W"), ("ng", "NG"), ("ck", "K"), ("qu", "K W"), ("kn", "N"),
    ("wr", "R"), ("ee", "IY"), ("ea", "IY"), ("oo", "UW"), ("ai", "EY"), ("ay", "EY"), ("oa", "OW"),
    ("ow", "OW"), ("ou", "AW"), ("oi", "OY"), ("oy", "OY"), ("au", "AO"), ("aw", "AO"), ("er", "ER"),
    ("ir", "ER"), ("ur", "ER"), ("ar", "AA R"), ("or", "AO R"),
    ("a", "AE"), ("b", "B"), ("c", "K"), ("d", "D"), ("e", "EH"), ("f", "F"), ("g", "G"), ("h", "HH"), ("i", "IH"),
    ("j", "JH"), ("k", "K"), ("l", "L"), ("m", "M"), ("n", "N"), ("o", "AA"), ("p", "P"), ("q", "K"), ("r", "R"),
    ("s", "S"), ("t", "T"), ("u", "AH"), ("v", "V"), ("w", "W"), ("x", "K S"), ("y", "IY"), ("z", "Z"),
)
_LONG = {"a": "EY", "e": "IY", "i": "AY", "o": "OW", "u": "UW"}
_LETTERS = {"a": "EY1", "b": "B IY1", "c": "S IY1", "d": "D IY1", "e": "IY1", "f": "EH1 F", "g": "JH IY1",
            "h": "EY1 CH", "i": "AY1", "j": "JH EY1", "k": "K EY1", "l": "EH1 L", "m": "EH1 M", "n": "EH1 N",
            "o": "OW1", "p": "P IY1", "q": "K Y UW1", "r": "AA1 R", "s": "EH1 S", "t": "T IY1", "u": "Y UW1",
            "v": "V IY1", "w": "D AH1 B AH0 L Y UW0", "x": "EH1 K S", "y": "W AY1", "z": "Z IY1"}


def _by_spelling(word):
    word = word.replace("'", "")
    lengthened = -1
    if len(word) > 2 and word[-1] == "e" and word[-2] not in "aeiouy" and word[-3] in _LONG:
        lengthened, word = len(word) - 3, word[:-1]                  # "make": long vowel, silent e
    units, at = [], 0
    while at < len(word):
        if at == lengthened:
            units += [_LONG[word[at]]]
            at += 1
            continue
        for spelling, sounds in _SPELLINGS:
            if word.startswith(spelling, at):
                if not (units and at and word[at] == word[at - 1] and len(spelling) == 1 and word[at] not in "aeiou"):
                    units += sounds.split()                         # a doubled consonant sounds once
                at += len(spelling)
                break
        else:
            at += 1
    stressed = False
    for i, unit in enumerate(units):
        if unit.rstrip("012") in _VOWEL_UNITS and not unit[-1].isdigit():
            units[i] = unit + ("0" if stressed else "1")
            stressed = True
    return units


_VOWEL_UNITS = {"AA", "AE", "AH", "AO", "AW", "AY", "EH", "ER", "EY", "IH", "IY", "OW", "OY", "UH", "UW"}


def _units(word):
    """ARPAbet units of one word as written (any case)."""
    words, low = dictionary(), word.lower().strip("'")
    if low in words:
        return words[low]
    if low.endswith("'s") and low[:-2] in words:
        units = words[low[:-2]]
        last = units[-1].rstrip("012")
        if last in ("S", "Z", "SH", "ZH", "CH", "JH"):
            return units + ["IH0", "Z"]
        return units + ["S" if last in ("P", "T", "K", "F", "TH") else "Z"]
    letters = low.replace("'", "")
    spelled = word.isupper() and 1 < len(letters) <= 5 or len(letters) > 1 and not set(letters) & set("aeiouy")
    if spelled:
        return [unit for letter in letters if letter in _LETTERS for unit in _LETTERS[letter].split()]
    return _by_spelling(letters)


def word_phones(word):
    """[(symbol, stress level), ...] of one word."""
    phones = []
    for unit in _units(word):
        name, level = unit.rstrip("012"), unit[-1] if unit[-1].isdigit() else ""
        symbols = ("ə",) if name == "AH" and level == "0" else ARPABET.get(name, ())
        for index, symbol in enumerate(symbols):
            phones.append((symbol, 1 if level == "1" and index == 0 else 0))
    return phones


def phrase_words(piece):
    """Words of a text piece (no punctuation) as lists of (symbol, stress level)."""
    words = []
    for raw in re.split(r"[\s\-/_]+", piece):
        word = "".join(c for c in raw if c == "'" or "a" <= c.lower() <= "z").strip("'")
        if word:
            phones = word_phones(word)
            if phones:
                words.append(phones)
    return words


def install(text):
    """Turn the namespace of liltts.text into an English front end."""
    punctuation = text["PUNCTUATION"]
    symbols = text["SYMBOLS"] + NEW_SYMBOLS
    ids = {symbol: index for index, symbol in enumerate(symbols)}
    vowels = tuple(text["rules"].VOWELS) + NEW_VOWELS
    sounding = frozenset(ids[s] for s in (text["UNKNOWN"],) + tuple(text["rules"].CONSONANTS) + NEW_CONSONANTS + vowels)

    def phonemize(value, auto_stress=None):
        if not isinstance(value, str) or not value.strip():
            raise ValueError("the text must be a non-empty string")
        parts = value.split(text["MARK"])
        count = lambda t: sum(len(phrase_words(p)) for p in text["_pieces"](t) if p not in punctuation)
        before = [count(normalize(head)) if head.strip() else 0
                  for head in ("".join(parts[:k]) for k in range(1, len(parts)))]
        result, said = text["Phonemes"](), 0
        result._append(text["START"])
        for piece in text["_pieces"](normalize("".join(parts))):
            if piece in punctuation:
                if result.symbols[-1] != piece:
                    result._append(piece)
                continue
            for word in phrase_words(piece):
                while before and before[0] <= said:
                    result.marks.append(len(result.symbols))
                    before.pop(0)
                said += 1
                if result.ids[-1] in sounding:
                    result._append(text["GAP"])
                for symbol, level in word:
                    result._append(symbol, level)
        result.marks.extend([len(result.symbols)] * len(before))
        result._append(text["END"])
        if not sounding.intersection(result.ids):
            raise text["UnreadableText"]("there is nothing to pronounce in this text")
        return result

    text.update(SYMBOLS=symbols, SYMBOL_ID=ids, SOUNDING_IDS=sounding,
                VOWEL_IDS=frozenset(ids[s] for s in vowels), FRONTEND_NAME="en",
                FRONTEND_IDENTITY={"frontend_version": "en-1", "language": "en", "phonemizer": "liltts.english",
                                   "symbols": list(symbols)},
                phonemize=phonemize)
