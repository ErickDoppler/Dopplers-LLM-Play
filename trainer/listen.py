"""Speaks a few sentences with the voice as it is now, without disturbing a running training.

    listen.py [project folder] [sentence]

The project defaults to the one the window has open. Runs on the processor, so the graphics card
stays with the training. Each training step gets its own folder under <project>/samples, and
samples/index.html plays them all, newest first.
"""
import collections
import html
import json
import os
import sys
import time
from pathlib import Path

import runner

SENTENCES = (
    "Hello there. My name is Dopplers, and I can read this to you.",
    "The meeting starts at 9:30 on March 3rd, and it costs $25.",
    "Would you like to hear a story about the quiet little village?",
)


def project_folder():
    if len(sys.argv) > 1:
        return Path(sys.argv[1])
    last = runner.read_ini(runner.HERE / "last.ini").get("project", "")
    if not last:
        sys.exit("No project yet: open one in the Voice Trainer first.")
    return Path(last)


def main():
    job = runner.Training(project_folder())
    # The voice assembled at the end, or else the newest save of the base voice.
    final = job.project / "output/voice.pt"
    saved = final if final.exists() else job.project / "runs/base/inference.pt"
    if not saved.exists():
        sys.exit("Nothing to hear yet: the first save comes after 500 steps of the base voice.")

    os.environ.update(LILTTS_AUTO_STRESS="0", LILTTS_CMUDICT=str(job.cmudict))
    sys.path[:0] = [str(job.code / "src")] if job.language != "en" else [str(job.english_code / "src")]
    import soundfile
    from liltts.checkpoint import load_checkpoint
    from liltts.speak import speak

    model = load_checkpoint(saved, "cpu")
    with open(job.recordings / "train.jsonl", encoding="utf-8") as handle:
        rows = [json.loads(line) for line in handle]
    counts = collections.Counter(row["voice_id"] for row in rows)
    voices = [name for name, _ in counts.most_common() if name in model.config.voice_names][:3]
    voices = voices or list(model.config.voice_names)[:3]       # recordings without these names
    sentences = sys.argv[2:] or SENTENCES

    label = "final" if saved == final else f"step-{model.step or 0:06d}"
    out = job.project / "samples" / label
    out.mkdir(parents=True, exist_ok=True)
    lines = []
    for voice in voices:
        for index, sentence in enumerate(sentences, 1):
            audio, _ = speak(model, sentence, voice)
            name = f"{voice}-{index}.wav"
            soundfile.write(str(out / name), audio, model.config.sampling_rate_hz, subtype="PCM_16")
            lines.append([name, voice, sentence])
            print(f"{label}  {voice}  {len(audio) / model.config.sampling_rate_hz:.1f} s  {sentence}")
    (out / "list.json").write_text(json.dumps({"made": time.strftime("%Y-%m-%d %H:%M"), "lines": lines}),
                                   encoding="utf-8")

    page = ['<!doctype html><meta charset="utf-8"><title>Voice samples</title>',
            "<style>body{font:15px system-ui;margin:24px}td{padding:4px 12px}audio{height:32px}</style>"]
    for folder in sorted((job.project / "samples").iterdir(), key=lambda f: f.name, reverse=True):
        if (folder / "list.json").exists():
            record = json.loads((folder / "list.json").read_text(encoding="utf-8"))
            page.append(f"<h2>{folder.name} <small>({record['made']})</small></h2><table>")
            page += [f'<tr><td>{voice}</td><td><audio controls preload="none" src="{folder.name}/{name}"></audio></td>'
                     f"<td>{html.escape(sentence)}</td></tr>" for name, voice, sentence in record["lines"]]
            page.append("</table>")
    index = job.project / "samples/index.html"
    index.write_text("".join(page), encoding="utf-8")
    if not os.environ.get("LISTEN_QUIET"):
        os.startfile(index)
    print(index)


if __name__ == "__main__":
    main()
