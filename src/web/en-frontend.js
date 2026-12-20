"use strict";
// English text -> the sound symbols of the English voice. The same reading as trainer/english/english.py, which the voice
// was trained with: a change in one needs the same change in the other.
self.EnFrontend = (() => {
  const PUNCTUATION = [",", ".", "?", "!", ";", ":", "\"", "'", "(", ")", "\u2014", "\u2026"];
  const ARPABET = {
    AA: ["ɑ"], AE: ["æ"], AH: ["ʌ"], AO: ["ɔ"], AW: ["aʊ"], AY: ["aɪ"], B: ["b"], CH: ["t͡ʃ"], D: ["d"], DH: ["ð"], EH: ["ɛ"],
    ER: ["ɝ"], EY: ["eɪ"], F: ["f"], G: ["ɡ"], HH: ["h"], IH: ["ɪ"], IY: ["i"], JH: ["d͡ʒ"], K: ["k"], L: ["l"], M: ["m"], N: ["n"],
    NG: ["ŋ"], OW: ["oʊ"], OY: ["ɔɪ"], P: ["p"], R: ["ɹ"], S: ["s"], SH: ["ʃ"], T: ["t"], TH: ["θ"], UH: ["ʊ"], UW: ["u"],
    V: ["v"], W: ["w"], Y: ["j"], Z: ["z"], ZH: ["ʒ"],
  };
  const ABBREVIATIONS = { mr: "mister", mrs: "missus", ms: "miz", dr: "doctor", st: "saint", mt: "mount", jr: "junior",
    sr: "senior", prof: "professor", capt: "captain", col: "colonel", gen: "general", lt: "lieutenant", sgt: "sergeant",
    rev: "reverend", vs: "versus", etc: "et cetera", "e.g": "for example", "i.e": "that is" };
  const ABBREVIATION_RE = new RegExp("\\b(" + Object.keys(ABBREVIATIONS).sort((a, b) => b.length - a.length)
    .map(k => k.replace(/\./g, "\\.")).join("|") + ")\\.", "gi");
  const QUOTES = { "\u2018": "'", "\u2019": "'", "`": "'", "\u02bc": "'", "\u201c": "\"", "\u201d": "\"", "\u201e": "\"", "\u00ab": "\"",
    "\u00bb": "\"", "\u2013": "\u2014", "\u2015": "\u2014", "\u2011": "-", "[": "(", "{": "(", "]": ")", "}": ")" };
  const NUMBER = "\\d+(?:,\\d{3})*";
  const ONES = ["zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven", "twelve",
    "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen"];
  const TENS = ["", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"];
  const SCALES = [[1000000000000n, "trillion"], [1000000000n, "billion"], [1000000n, "million"], [1000n, "thousand"]];
  const ORDINALS = { one: "first", two: "second", three: "third", five: "fifth", eight: "eighth", nine: "ninth", twelve: "twelfth" };

  // numbers in words, as num2words writes them
  function cardinal(value) {
    const n = BigInt(value);
    if (n < 20n) return ONES[Number(n)];
    if (n < 100n) return TENS[Number(n / 10n)] + (n % 10n ? "-" + ONES[Number(n % 10n)] : "");
    if (n < 1000n) return ONES[Number(n / 100n)] + " hundred" + (n % 100n ? " and " + cardinal(n % 100n) : "");
    if (n >= 1000000000000000n) return String(n).split("").map(d => ONES[+d]).join(" ");   // too long to name: digit by digit
    for (const [size, name] of SCALES) {
      if (n < size) continue;
      const rest = n % size;
      return cardinal(n / size) + " " + name + (rest ? (rest < 100n ? " and " : " ") + cardinal(rest) : "");
    }
  }
  const ordinal = value => cardinal(value).replace(/[a-z]+$/, w => ORDINALS[w] || (w.endsWith("y") ? w.slice(0, -1) + "ieth" : w + "th"));
  function year(value) {
    const high = Math.floor(value / 100), low = value % 100;
    if (high % 10 === 0 && low < 10) return cardinal(value);
    return cardinal(high) + " " + (low === 0 ? "hundred" : low < 10 ? "oh-" + ONES[low] : cardinal(low));
  }
  const say = words => " " + words + " ";
  const whole = digits => digits.replace(/,/g, "");
  function money(match, sign, digits, cents) {
    const unit = { "$": ["dollar", "cent"], "£": ["pound", "penny"], "€": ["euro", "cent"] }[sign];
    const sum = BigInt(whole(digits));
    let text = say(cardinal(sum)) + unit[0] + (sum === 1n ? "" : "s");
    if (cents) {
      const part = +(cents + "0").slice(0, 2);
      text += " and " + say(cardinal(part)) + (part === 1 ? unit[1] : unit[1] === "penny" ? "pence" : unit[1] + "s");
    }
    return text;
  }
  function time(match, h, m) {
    const hour = +h, minute = +m;
    if (minute === 0) return say(cardinal(hour)) + (hour <= 12 ? "o'clock" : "hundred");
    return say(cardinal(hour)) + (minute < 10 ? "oh " : "") + say(cardinal(minute));
  }

  function normalize(text) {
    text = text.replace(/[\u2018\u2019`\u02bc\u201c\u201d\u201e\u00ab\u00bb\u2013\u2015\u2011\[\]{}]/g, c => QUOTES[c]).normalize("NFC");
    text = text.replace(/\.{3,}/g, "\u2026").replace(/-{2,}|\s-\s|^-\s/g, "\u2014");
    text = text.replace(ABBREVIATION_RE, (m, k) => ABBREVIATIONS[k.toLowerCase()]);
    text = text.replace(/&/g, " and ").replace(/@/g, " at ").replace(/\+/g, " plus ").replace(/=/g, " equals ");
    text = text.replace(new RegExp("([$£€])(" + NUMBER + ")(?:\\.(\\d{1,2}))?", "g"), money);
    text = text.replace(/\b(\d{1,2}):(\d{2})\b/g, time);
    text = text.replace(new RegExp("(" + NUMBER + ")\\s*%", "g"), (m, d) => say(cardinal(whole(d))) + "percent");
    text = text.replace(new RegExp("(" + NUMBER + ")(st|nd|rd|th)\\b", "g"), (m, d) => say(ordinal(whole(d))));
    text = text.replace(/\b(1[1-9]\d\d|20\d\d)\b(?![.,]\d)/g, (m, d) => say(year(+d)));
    text = text.replace(new RegExp("(" + NUMBER + ")\\.(\\d+)", "g"),
      (m, d, f) => say(cardinal(whole(d))) + "point " + f.split("").map(x => say(cardinal(x))).join(" "));
    text = text.replace(new RegExp(NUMBER, "g"), m => say(cardinal(whole(m))));
    text = text.normalize("NFD").replace(/[\u0300-\u036f]/g, "");     // café -> cafe
    return text.replace(/\s+([,.?!;:\u2026)])/g, "$1").replace(/\s+/g, " ").trim();
  }

  const words = new Map();
  function install(dictionary) {        // the text of cmudict.dict
    for (const line of dictionary.split("\n")) {
      const parts = line.split("#", 1)[0].trim().split(/\s+/);
      if (parts.length > 1 && !line.startsWith(";;;") && !parts[0].includes("(")) words.set(parts[0].toLowerCase(), parts.slice(1));
    }
  }

  // the user's own sounds for words (DATA\pronounce.txt), asked before the dictionary
  const mine = new Map();
  function own(sounds) {                // { word: ["V", "AE1", ...] }
    mine.clear();
    for (const [word, units] of Object.entries(sounds || {})) mine.set(word.toLowerCase(), units);
  }
  const has = word => mine.has(word) || words.has(word);
  const get = word => mine.get(word) || words.get(word);

  // spelling rules for unknown words, longest first
  const SPELLINGS = [["tion", "SH AH0 N"], ["sion", "ZH AH0 N"], ["igh", "AY"], ["tch", "CH"], ["dge", "JH"], ["th", "TH"],
    ["sh", "SH"], ["ch", "CH"], ["ph", "F"], ["wh", "W"], ["ng", "NG"], ["ck", "K"], ["qu", "K W"], ["kn", "N"], ["wr", "R"],
    ["ee", "IY"], ["ea", "IY"], ["oo", "UW"], ["ai", "EY"], ["ay", "EY"], ["oa", "OW"], ["ow", "OW"], ["ou", "AW"], ["oi", "OY"],
    ["oy", "OY"], ["au", "AO"], ["aw", "AO"], ["er", "ER"], ["ir", "ER"], ["ur", "ER"], ["ar", "AA R"], ["or", "AO R"],
    ["a", "AE"], ["b", "B"], ["c", "K"], ["d", "D"], ["e", "EH"], ["f", "F"], ["g", "G"], ["h", "HH"], ["i", "IH"], ["j", "JH"],
    ["k", "K"], ["l", "L"], ["m", "M"], ["n", "N"], ["o", "AA"], ["p", "P"], ["q", "K"], ["r", "R"], ["s", "S"], ["t", "T"],
    ["u", "AH"], ["v", "V"], ["w", "W"], ["x", "K S"], ["y", "IY"], ["z", "Z"]];
  const LONG = { a: "EY", e: "IY", i: "AY", o: "OW", u: "UW" };
  const LETTERS = { a: "EY1", b: "B IY1", c: "S IY1", d: "D IY1", e: "IY1", f: "EH1 F", g: "JH IY1", h: "EY1 CH", i: "AY1",
    j: "JH EY1", k: "K EY1", l: "EH1 L", m: "EH1 M", n: "EH1 N", o: "OW1", p: "P IY1", q: "K Y UW1", r: "AA1 R", s: "EH1 S",
    t: "T IY1", u: "Y UW1", v: "V IY1", w: "D AH1 B AH0 L Y UW0", x: "EH1 K S", y: "W AY1", z: "Z IY1" };
  const VOWELS = new Set(["AA", "AE", "AH", "AO", "AW", "AY", "EH", "ER", "EY", "IH", "IY", "OW", "OY", "UH", "UW"]);
  const bare = unit => unit.replace(/[012]+$/, "");

  function bySpelling(word) {
    word = word.replace(/'/g, "");
    let lengthened = -1;
    const n = word.length;
    if (n > 2 && word[n - 1] === "e" && !"aeiouy".includes(word[n - 2]) && LONG[word[n - 3]]) { lengthened = n - 3; word = word.slice(0, -1); }
    const units = [];
    let at = 0;
    while (at < word.length) {
      if (at === lengthened) { units.push(LONG[word[at]]); at++; continue; }
      const hit = SPELLINGS.find(([s]) => word.startsWith(s, at));
      if (!hit) { at++; continue; }
      const [spelling, sounds] = hit;
      if (!(units.length && at && word[at] === word[at - 1] && spelling.length === 1 && !"aeiou".includes(word[at])))
        units.push(...sounds.split(" "));                   // a doubled consonant sounds once
      at += spelling.length;
    }
    let stressed = false;
    for (let i = 0; i < units.length; i++)
      if (VOWELS.has(bare(units[i])) && !/\d$/.test(units[i])) { units[i] += stressed ? "0" : "1"; stressed = true; }
    return units;
  }

  function unitsOf(word) {
    const low = word.toLowerCase().replace(/^'+|'+$/g, "");
    if (has(low)) return get(low);
    if (low.endsWith("'s") && has(low.slice(0, -2))) {
      const units = get(low.slice(0, -2)), last = bare(units[units.length - 1]);
      if (["S", "Z", "SH", "ZH", "CH", "JH"].includes(last)) return units.concat("IH0", "Z");
      return units.concat(["P", "T", "K", "F", "TH"].includes(last) ? "S" : "Z");
    }
    const letters = low.replace(/'/g, "");
    const capitals = word === word.toUpperCase() && word !== word.toLowerCase();
    if ((capitals && letters.length > 1 && letters.length <= 5) || (letters.length > 1 && !/[aeiouy]/.test(letters)))
      return letters.split("").flatMap(l => LETTERS[l] ? LETTERS[l].split(" ") : []);
    return bySpelling(letters);
  }

  function wordPhones(word) {
    const phones = [];
    for (const unit of unitsOf(word)) {
      const name = bare(unit), level = /\d$/.test(unit) ? unit.slice(-1) : "";
      const symbols = name === "AH" && level === "0" ? ["ə"] : ARPABET[name] || [];
      symbols.forEach((symbol, i) => phones.push([symbol, level === "1" && i === 0 ? 1 : 0]));
    }
    return phones;
  }

  const phraseWords = piece => piece.split(/[\s\-\/_]+/)
    .map(raw => raw.replace(/[^A-Za-z']/g, "").replace(/^'+|'+$/g, ""))
    .filter(Boolean).map(wordPhones).filter(phones => phones.length);

  // punctuation marks and the stretches of text between them, in order
  function pieces(text) {
    const out = [];
    let start = 0;
    const close = end => { const w = text.slice(start, end).trim(); if (w) out.push(w); };
    for (let i = 0; i < text.length; i++) {
      const c = text[i];
      if (!PUNCTUATION.includes(c)) continue;
      if (c === "'" && i > 0 && i < text.length - 1 && /\p{L}/u.test(text[i - 1]) && /\p{L}/u.test(text[i + 1])) continue;
      close(i); out.push(c); start = i + 1;
    }
    close(text.length);
    return out;
  }

  // symbols: the list that comes with the model. Returns { symbols, ids, stress }, or null when nothing can be said.
  function phonemize(text, symbols) {
    const id = new Map(symbols.map((s, i) => [s, i]));
    const silent = new Set(["<pad>", "<bos>", "<eos>", "<sp>", ...PUNCTUATION]);
    const out = { symbols: [], ids: [], stress: [] };
    const add = (s, level = 0) => { out.symbols.push(s); out.ids.push(id.get(s)); out.stress.push(level); };
    const last = () => out.symbols[out.symbols.length - 1];
    let sounding = false;
    add("<bos>");
    for (const piece of pieces(normalize(text))) {
      if (PUNCTUATION.includes(piece)) { if (last() !== piece) add(piece); continue; }
      for (const word of phraseWords(piece)) {
        if (!silent.has(last())) add("<sp>");
        for (const [symbol, level] of word) { add(symbol, level); sounding = true; }
      }
    }
    add("<eos>");
    return sounding ? out : null;
  }

  return { install, own, normalize, phonemize };
})();
