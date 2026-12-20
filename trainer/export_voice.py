"""Turns a finished English voice into the files Dopplers LLM Play reads: MODEL/liltts-en.

    export_voice.py <project folder> <output folder> <id>=<name> [<id>=<name> ...]

Each pair is a voice of the model and the name the app shows for it, e.g. "L1088=Anna (woman)".
Writes model.onnx, voice.json, cmudict.dict.gz and NOTICE.txt. Run it with the trainer's Python.
A <project folder>/notice.txt, when there is one, replaces what NOTICE.txt says about where the voice comes from
(for voices not trained on LibriTTS-R).
"""
import gzip
import json
import os
import sys
from pathlib import Path

import runner

NOTICE = """English voice for Dopplers LLM Play.

model.onnx      a liltts voice (https://github.com/skypro1111/liltts, code Apache-2.0, base voice MIT),
                trained further on English recordings of LibriTTS-R (https://www.openslr.org/141/),
                by Koizumi et al., licence CC BY 4.0 (https://creativecommons.org/licenses/by/4.0/).
                LibriTTS-R is made from LibriVox readings.
cmudict.dict.gz the CMU Pronouncing Dictionary, Copyright (C) 1993-2015 Carnegie Mellon University,
                BSD 2-clause licence, reproduced below.

"""


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    job = runner.Training(Path(sys.argv[1]))
    out = Path(sys.argv[2])
    saved = job.project / "output/voice.pt"
    if job.language != "en" or not saved.exists():
        sys.exit("This needs a finished English voice (output/voice.pt).")

    os.environ.update(LILTTS_AUTO_STRESS="0", LILTTS_CMUDICT=str(job.cmudict))
    sys.path.insert(0, str(job.english_code / "src"))
    from liltts.checkpoint import load_checkpoint
    from liltts.export import export_onnx
    from torch.onnx._internal.torchscript_exporter import onnx_proto_utils

    # Only looks for custom functions, of which this model has none, and needs the onnx package to do it.
    onnx_proto_utils._add_onnxscript_fn = lambda proto, opsets: proto

    model = load_checkpoint(saved, "cpu")
    out.mkdir(parents=True, exist_ok=True)
    record = export_onnx(model, out / "model.onnx")

    names = list(record["voices"])
    voices = []
    for pair in sys.argv[3:]:
        voice, _, shown = pair.partition("=")
        if voice not in names:
            sys.exit(f"The model has no voice {voice}.")
        voices.append({"name": shown or voice, "index": names.index(voice), "man": "(man)" in shown})
    (out / "voice.json").write_text(json.dumps({"rate": record["sample_rate"], "symbols": record["symbols"],
                                                "voices": voices}, ensure_ascii=False), encoding="utf-8")
    (out / "cmudict.dict.gz").write_bytes(gzip.compress(job.cmudict.read_bytes(), 9, mtime=0))
    licence = (job.cmudict.parent / "LICENSE").read_text(encoding="utf-8")
    notice = NOTICE
    if job.v2:                              # v2 has no base voice to continue: only the vocoder was there before
        notice = notice.replace("base voice MIT),\n                trained further on",
                                "vocoder MIT),\n                liltts v2 trained on")
        assert notice != NOTICE
    own = job.project / "notice.txt"
    if own.exists():
        start, end = notice.index("model.onnx"), notice.index("cmudict.dict.gz")
        notice = notice[:start] + own.read_text(encoding="utf-8").strip() + "\n" + notice[end:]
    (out / "NOTICE.txt").write_text(notice + licence, encoding="utf-8")
    print(f"{out}: {(out / 'model.onnx').stat().st_size} bytes, voices: {', '.join(v['name'] for v in voices)}")


if __name__ == "__main__":
    main()
