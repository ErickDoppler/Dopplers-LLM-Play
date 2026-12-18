# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 Erick Doppler
"""Make an English copy of liltts:  python install.py <liltts folder> <new folder>

The liltts folder stays as it is. Every change is checked to match exactly once, so another version
of liltts stops here instead of giving something half English.
"""
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
MARK = "\n\n# liltts-english\n"


def change(path, old, new):
    text = path.read_text(encoding="utf-8")
    if text.count(old) != 1:
        raise SystemExit(f"{path.name}: expected once, found {text.count(old)} times: {old!r}")
    path.write_text(text.replace(old, new), encoding="utf-8", newline="\n")


def append(path, text):
    with open(path, "a", encoding="utf-8", newline="\n") as handle:
        handle.write(MARK + text)


def make(source, target):
    source, target = Path(source).resolve(), Path(target).resolve()
    if not (source / "src/liltts/text.py").is_file():
        raise SystemExit(f"{source} is not a liltts folder")
    if target.exists():
        raise SystemExit(f"{target} exists already: give a new folder")
    shutil.copytree(source, target, ignore=shutil.ignore_patterns(".git", ".venv", "venv", "__pycache__", "*.egg-info"))
    package = target / "src/liltts"
    shutil.copy(HERE / "english.py", package / "english.py")
    shutil.copy(HERE / "cmudict.dict", package / "cmudict.dict")
    shutil.copy(HERE / "cmudict.LICENSE", package / "cmudict.LICENSE")
    append(package / "text.py", "from .english import install as _install\n\n_install(globals())\n")
    append(package / "alignment.py",
           "from . import english as _english\n\n"
           "VOICELESS_IDS = VOICELESS_IDS | frozenset(SYMBOL_ID[s] for s in _english.VOICELESS)\n"
           "FRICATIVE_IDS = FRICATIVE_IDS | frozenset(SYMBOL_ID[s] for s in _english.FRICATIVES)\n")
    append(package / "recogniser.py", "from .english import LABELS as _LABELS_EN\n\nSYMBOL_LABEL.update(_LABELS_EN)\n")
    # A run continued from the Ukrainian model has a longer symbol table; the old rows are kept.
    change(package / "trainer.py", 'ADDED_FREELY = ("voice_names",', 'ADDED_FREELY = ("symbol_count", "voice_names",')
    return target


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    print(make(sys.argv[1], sys.argv[2]))
