# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Erick Doppler
"""Make the recording lists from LibriTTS-R: python libritts.py <LibriTTS_R folder> <output folder>

Writes train.jsonl, validation.jsonl and test.jsonl; every speaker becomes a voice (L<number>).
"""
import json
import os
import re
import sys
import wave
from pathlib import Path


def seconds(path):
    """Length of a 24 kHz recording, or 0 when the file is cut short or unreadable."""
    try:
        with wave.open(str(path)) as handle:
            frames, rate, width = handle.getnframes(), handle.getframerate(), handle.getsampwidth()
        if rate != 24000 or path.stat().st_size < frames * width:
            return 0
        return frames / rate
    except (OSError, EOFError, wave.Error):
        return 0


def main(source, output, limit=0):
    source, output = Path(source), Path(output)
    output.mkdir(parents=True, exist_ok=True)
    rows = []
    for audio in sorted(source.rglob("*.wav")):
        text = audio.with_name(audio.stem + ".normalized.txt")
        if not text.is_file() or not 1.0 <= seconds(audio) <= 15.0:
            continue
        rows.append({"id": audio.stem, "text": text.read_text(encoding="utf-8").strip(),
                     "voice_id": "L" + audio.stem.split("_")[0],
                     "audio": os.path.relpath(audio, output).replace("\\", "/")})
    # liltts refuses a sentence that occurs in two of the lists, and short ones repeat: keep the first.
    seen = set()
    rows = [r for r in rows if not (key := " ".join(re.findall(r"[a-z0-9']+", r["text"].lower()))) in seen
            and not seen.add(key)]
    if limit:
        rows = rows[:limit]
    if len(rows) < 20:
        raise SystemExit(f"only {len(rows)} usable recordings under {source}")
    # Every 100th recording of each split is held back; the same files every time.
    every = 100 if len(rows) >= 2000 else 12
    splits = {"validation": rows[0::every], "test": rows[1::every],
              "train": [r for i, r in enumerate(rows) if i % every > 1]}
    for name, part in splits.items():
        with open(output / f"{name}.jsonl", "w", encoding="utf-8", newline="\n") as handle:
            handle.writelines(json.dumps(row, ensure_ascii=False) + "\n" for row in part)
        print(name, len(part))
    print("voices:", len({r["voice_id"] for r in rows}))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 0)
