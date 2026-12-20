"""A page to hear the readers in the recordings and mark the ones to leave out of training.

    readers.py [project folder]

The project defaults to the one the window has open. Opens http://127.0.0.1:8791 in the browser; Submit
writes <project>/bad-readers.json. The first start measures every reader (roughest first on the page) and
keeps the result in <project>/readers.json. Nothing here changes the recordings or a training.
"""
import collections
import http.server
import json
import os
import re
import sys
import time
import webbrowser
from pathlib import Path

import numpy as np
import soundfile

import runner

PORT = 8791
CLIPS = 5               # per reader


def sound_of(path):
    """(tremble in cents, clarity in dB, pitch in Hz) of a recording, or None where no steady voice is found."""
    wave, rate = soundfile.read(str(path), dtype="float64")
    size, hop, low, high = int(rate * 0.043), int(rate * 0.005), rate // 400, rate // 60
    if wave.ndim > 1 or len(wave) < 2 * size:
        return None
    window = np.hanning(size)
    frames = np.lib.stride_tricks.sliding_window_view(wave, size)[::hop]
    frames = (frames - frames.mean(1, keepdims=True)) * window
    level = np.sqrt((frames ** 2).mean(1))
    auto = np.fft.irfft(np.abs(np.fft.rfft(frames, 2 * size)) ** 2)[:, :high + 2]
    shape = np.fft.irfft(np.abs(np.fft.rfft(window, 2 * size)) ** 2)[:high + 2]
    auto = auto / np.maximum(auto[:, :1], 1e-12) / (shape / shape[0])       # corrected for the window
    lag, at = low + auto[:, low:high + 1].argmax(1), np.arange(len(auto))
    a, b, c = auto[at, lag - 1], auto[at, lag], auto[at, lag + 1]
    bend = a - 2 * b + c
    fine = lag + np.clip(0.5 * (a - c) / np.where(np.abs(bend) < 1e-9, 1, bend), -0.5, 0.5)
    cents = 1200 * np.log2(rate / fine)
    voiced = (b > 0.6) & (level > 0.1 * np.percentile(level, 95))
    shake, start = [], None
    for i in range(len(voiced) + 1):
        good = i < len(voiced) and voiced[i] and (start is None or abs(cents[i] - cents[i - 1]) < 150)
        if good and start is None:
            start = i
        elif not good and start is not None:
            if i - start >= 24:         # 120 ms without a break; the tremble is what a 75 ms average leaves
                run = cents[start:i]
                shake.append((run - np.convolve(run, np.ones(15) / 15, "same"))[7:-7])
            start = None
    if not shake:
        return None
    strength = np.clip(b[voiced], 0, 0.999)
    return (float(np.sqrt((np.concatenate(shake) ** 2).mean())),
            float(np.median(10 * np.log10(strength / (1 - strength)))), float(np.median(rate / fine[voiced])))


def look(job):
    """Every reader with its example clips, roughest first."""
    rows = collections.defaultdict(list)
    for part in ("train", "validation", "test"):
        with open(job.recordings / f"{part}.jsonl", encoding="utf-8") as handle:
            for line in handle:
                row = json.loads(line)
                rows[row["voice_id"]].append(row)
    readers = []
    for number, (voice, own) in enumerate(sorted(rows.items()), 1):
        paths = [(job.recordings / row["audio"]).resolve() for row in own]
        fitting = [i for i, row in enumerate(own) if 50 <= len(row["text"]) <= 150]
        if len(fitting) < CLIPS:
            fitting = sorted(range(len(own)), key=lambda i: abs(len(own[i]["text"]) - 90))[:CLIPS]
        chosen = [fitting[int(i * len(fitting) / CLIPS)] for i in range(CLIPS)] if len(fitting) > CLIPS else fitting
        found = [f for f in (sound_of(paths[i]) for i in chosen) if f]
        tremble, clarity, pitch = np.median(np.array(found), 0).tolist() if found else (99.0, 0.0, 0.0)
        readers.append({"id": voice, "count": len(own), "minutes": sum(soundfile.info(str(p)).duration for p in paths) / 60,
                        "tremble": tremble, "clarity": clarity, "pitch": pitch,
                        "clips": [{"path": str(paths[i]), "text": own[i]["text"]} for i in chosen]})
        if number % 20 == 0:
            print(f"{number} of {len(rows)} readers measured", flush=True)
    shaky = {r["id"]: n for n, r in enumerate(sorted(readers, key=lambda r: -r["tremble"]))}
    rough = {r["id"]: n for n, r in enumerate(sorted(readers, key=lambda r: r["clarity"]))}
    return sorted(readers, key=lambda r: shaky[r["id"]] + rough[r["id"]])


PAGE = """<!doctype html><html lang="en"><meta charset="utf-8"><title>Check the readers</title>
<style>
:root{color-scheme:light dark}
body{font:15px system-ui;margin:0 auto;max-width:900px;padding:0 20px 60px}
header{position:sticky;top:0;background:Canvas;padding:14px 0;border-bottom:1px solid #8886;z-index:1}
header p{margin:0 0 8px}button,select{font:inherit;padding:5px 12px}
.r{display:flex;gap:14px;align-items:center;padding:9px 8px;border-bottom:1px solid #8883;scroll-margin:130px}
.r.now{outline:2px solid Highlight;outline-offset:-2px}.r.bad b{color:#d33;text-decoration:line-through}
.r b{width:62px}.r .i{width:190px;opacity:.75;font-size:13px}.r .c{display:flex;gap:5px;flex:1;flex-wrap:wrap}
.r label{padding:6px;white-space:nowrap}.heard{opacity:.5}button.on{outline:3px solid Highlight}
#text{min-height:1.4em;opacity:.8;font-size:14px}#said{margin-left:8px}
</style>
<header><p><strong>Tick the readers that sound bad, then press Submit.</strong>
These are the real recordings the voice learns from. Likely worst first.</p>
<p>Keys: <b>Space</b> play or stop, <b>&darr; &uarr;</b> next or previous reader, <b>X</b> bad or not.</p>
<select id="show"><option value="all">All readers</option><option value="men">Men (low voices)</option>
<option value="women">Women (high voices)</option><option value="bad">Ticked as bad</option><option value="new">Not heard yet</option></select>
<button id="send">Submit</button><span id="said" role="status"></span><div id="sum"></div><div id="text"></div></header>
<main id="list"></main>
<script>
const readers = /*READERS*/, sent = /*SENT*/, key = "readers:" + /*PROJECT*/;
let kept = {}; try { kept = JSON.parse(localStorage.getItem(key)) || {}; } catch (e) {}
const bad = new Set(kept.bad || sent), heard = new Set(kept.heard || []);
const $ = id => document.getElementById(id), sound = new Audio();
let now = -1, clip = -1, all = false;
const row = [];
function keep() { localStorage.setItem(key, JSON.stringify({bad: [...bad], heard: [...heard]})); }
function sum() {
  const left = readers.filter(r => !bad.has(r.id)), hours = l => (l.reduce((s, r) => s + r.minutes, 0) / 60).toFixed(1);
  $("sum").textContent = `Heard ${heard.size} of ${readers.length}. Bad: ${bad.size}. Left for training: ${left.length} readers, ${hours(left)} of ${hours(readers)} hours.`;
}
function paint(i) {
  const r = readers[i], e = row[i];
  e.classList.toggle("now", i === now); e.classList.toggle("bad", bad.has(r.id)); e.classList.toggle("heard", heard.has(r.id) && i !== now);
  e.querySelector("input").checked = bad.has(r.id);
  e.querySelectorAll("[data-n]").forEach((b, n) => b.classList.toggle("on", i === now && n === clip && !sound.paused));
}
function pick(i) { const old = now; now = i; if (old >= 0) paint(old); paint(i); row[i].scrollIntoView({block: "nearest"}); }
function play(i, n, rest) {
  pick(i); clip = n; all = rest; heard.add(readers[i].id); keep(); sum();
  $("text").textContent = readers[i].id + ": " + readers[i].texts[n];
  sound.src = `/clip/${readers[i].id}/${n}`; sound.play().catch(() => {}); paint(i);
}
function stop() { all = false; sound.pause(); if (now >= 0) paint(now); }
function mark(i, on) { on ? bad.add(readers[i].id) : bad.delete(readers[i].id); keep(); sum(); paint(i); $("said").textContent = "Not submitted yet"; }
sound.onplaying = () => now >= 0 && paint(now);
sound.onended = () => { if (all && clip + 1 < readers[now].texts.length) play(now, clip + 1, true); else stop(); };
sound.onerror = () => { $("text").textContent = "This recording could not be played. Is the black window still open?"; };
readers.forEach((r, i) => {
  const e = document.createElement("div"); e.className = "r"; row.push(e);
  e.innerHTML = `<b>${r.id}</b><span class="i">${r.pitch < 160 ? "low voice" : "high voice"}, ${r.count} recordings, ${r.minutes.toFixed(0)} min</span>
    <span class="c"><button data-all>Play</button>${r.texts.map((t, n) => `<button data-n="${n}" aria-label="Example ${n + 1}">${n + 1}</button>`).join("")}</span>
    <label><input type="checkbox"> bad</label>`;
  e.querySelector("[data-all]").onclick = ev => { ev.target.blur(); play(i, 0, true); };
  e.querySelectorAll("[data-n]").forEach(b => b.onclick = () => { b.blur(); play(i, +b.dataset.n, false); });
  e.querySelector("input").onchange = ev => { const on = ev.target.checked; ev.target.blur(); pick(i); mark(i, on); };    // pick() repaints the box
  $("list").append(e);
});
function shown(r) { const v = $("show").value; return v === "men" ? r.pitch < 160 : v === "women" ? r.pitch >= 160 : v === "bad" ? bad.has(r.id) : v === "new" ? !heard.has(r.id) : true; }
$("show").onchange = () => { readers.forEach((r, i) => row[i].hidden = !shown(r)); row.forEach(e => e.style.display = e.hidden ? "none" : ""); $("show").blur(); };
function step(d) { let i = now; do i += d; while (i >= 0 && i < readers.length && row[i].hidden); if (i >= 0 && i < readers.length) play(i, 0, true); }
document.onkeydown = e => {
  if (e.ctrlKey || e.altKey || e.metaKey || e.target.tagName === "SELECT") return;
  if (e.code === "Space" && e.target.tagName !== "BUTTON") { e.preventDefault(); if (!sound.paused) stop(); else if (now < 0) step(1); else play(now, 0, true); }
  else if (e.code === "ArrowDown") { e.preventDefault(); step(1); }
  else if (e.code === "ArrowUp") { e.preventDefault(); step(-1); }
  else if (e.code === "KeyX" && now >= 0) mark(now, !bad.has(readers[now].id));
};
$("send").onclick = async () => {
  $("send").blur(); $("said").textContent = "Saving...";
  try {
    const answer = await fetch("/submit", {method: "POST", headers: {"Content-Type": "application/json"}, body: JSON.stringify({bad: [...bad], heard: [...heard]})});
    if (!answer.ok) throw new Error(await answer.text());
    $("said").textContent = `Saved: ${(await answer.json()).bad} bad readers.`;
  } catch (e) { $("said").textContent = "Not saved. Open readers.bat again and press Submit; your ticks are kept here."; }
};
readers.forEach((r, i) => paint(i)); sum();
</script></html>"""


def serve(job, readers):
    known = {r["id"]: r for r in readers}
    result = job.project / "bad-readers.json"
    shown = [{**{k: r[k] for k in ("id", "count", "minutes", "pitch")}, "texts": [c["text"] for c in r["clips"]]} for r in readers]

    class Handler(http.server.BaseHTTPRequestHandler):
        def answer(self, code, body, kind):
            self.send_response(code)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def ours(self):                 # no other site may read from or write to this page
            return (self.headers.get("Host") == f"127.0.0.1:{PORT}"
                    and self.headers.get("Origin") in (None, f"http://127.0.0.1:{PORT}"))

        def do_GET(self):
            clip = re.fullmatch(r"/clip/(\w+)/(\d)", self.path)
            if not self.ours():
                self.answer(403, b"", "text/plain")
            elif clip and clip[1] in known and int(clip[2]) < len(known[clip[1]]["clips"]):
                self.answer(200, Path(known[clip[1]]["clips"][int(clip[2])]["path"]).read_bytes(), "audio/wav")
            elif self.path == "/":
                sent = json.loads(result.read_text(encoding="utf-8"))["bad"] if result.exists() else []
                page = PAGE
                for mark, value in (("READERS", shown), ("SENT", sent), ("PROJECT", str(job.project))):
                    page = page.replace(f"/*{mark}*/", json.dumps(value).replace("<", "\\u003c"))
                self.answer(200, page.encode(), "text/html; charset=utf-8")
            else:
                self.answer(404, b"", "text/plain")

        def do_POST(self):
            size = int(self.headers.get("Content-Length") or 0)
            if not self.ours() or self.path != "/submit" or self.headers.get("Content-Type") != "application/json" or size > 100000:
                return self.answer(403, b"", "text/plain")
            given = json.loads(self.rfile.read(size))
            bad, heard = (sorted(set(given[k]) & set(known)) for k in ("bad", "heard"))
            part = result.with_suffix(".part")
            part.write_text(json.dumps({"made": time.strftime("%Y-%m-%d %H:%M"), "bad": bad, "heard": heard}, indent=1), encoding="utf-8")
            os.replace(part, result)
            print(f"{len(bad)} bad readers saved to {result}", flush=True)
            self.answer(200, json.dumps({"bad": len(bad)}).encode(), "application/json")

        def log_message(self, *_):
            pass

    class Server(http.server.ThreadingHTTPServer):
        allow_reuse_address = False     # on Windows a second start would share the port

    try:
        server = Server(("127.0.0.1", PORT), Handler)
    except OSError:
        print("The page is already running; opening it.")
        server = None
    if not os.environ.get("LISTEN_QUIET"):
        webbrowser.open(f"http://127.0.0.1:{PORT}/")
    if server:
        print(f"http://127.0.0.1:{PORT}/  Keep this window open while you listen.", flush=True)
        server.serve_forever()


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else runner.read_ini(runner.HERE / "last.ini").get("project", "")
    if not folder:
        sys.exit("No project yet: open one in the Voice Trainer first.")
    job = runner.Training(Path(folder))
    stored = job.project / "readers.json"
    if not stored.exists():
        print("Measuring the readers; this is done once.", flush=True)
        stored.write_text(json.dumps(look(job)), encoding="utf-8")
    serve(job, json.loads(stored.read_text(encoding="utf-8")))


if __name__ == "__main__":
    main()
