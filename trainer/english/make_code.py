"""Make the English copy of liltts: python make_code.py <liltts folder> <new folder>

The downloaded liltts stays as it is. Each change is checked to match exactly once, so a different
version of liltts stops here instead of training something half English.
"""
import hashlib
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def fingerprint(source):
    digest = hashlib.sha256()
    for path in [HERE / "english.py", HERE / "make_code.py", *sorted((source / "src/liltts").glob("*.py"))]:
        digest.update(path.read_bytes())
    return digest.hexdigest()


def change(path, old, new):
    text = path.read_text(encoding="utf-8")
    if text.count(old) != 1:
        raise SystemExit(f"{path.name}: expected once, found {text.count(old)} times: {old!r}")
    path.write_text(text.replace(old, new), encoding="utf-8", newline="\n")


def append(path, text):
    with open(path, "a", encoding="utf-8", newline="\n") as handle:
        handle.write(text)


def make(source, target):
    source, target = Path(source), Path(target)
    stamp, wanted = target / "english.stamp", fingerprint(source)
    if stamp.exists() and stamp.read_text() == wanted:
        return target
    for part in ("src", "scripts"):
        shutil.copytree(source / part, target / part, dirs_exist_ok=True,
                        ignore=shutil.ignore_patterns("__pycache__", "*.egg-info"))
    for name in ("LICENSE", "NOTICE"):
        shutil.copy(source / name, target / name)
    package = target / "src/liltts"
    shutil.copy(HERE / "english.py", package / "english.py")
    append(package / "text.py", "\n\n# English build (Voice Trainer).\nfrom .english import install as _install\n\n"
                                "_install(globals())\n")
    append(package / "alignment.py",
           "\n\n# English build (Voice Trainer).\nfrom . import english as _english\n\n"
           "VOICELESS_IDS = VOICELESS_IDS | frozenset(SYMBOL_ID[s] for s in _english.VOICELESS)\n"
           "FRICATIVE_IDS = FRICATIVE_IDS | frozenset(SYMBOL_ID[s] for s in _english.FRICATIVES)\n")
    append(package / "recogniser.py",
           "\n\n# English build (Voice Trainer).\nfrom .english import LABELS as _LABELS_EN\n\n"
           "SYMBOL_LABEL.update(_LABELS_EN)\n")
    # A run continued from the Ukrainian model has a longer symbol table; the old rows are kept.
    change(package / "trainer.py", 'ADDED_FREELY = ("voice_names",', 'ADDED_FREELY = ("symbol_count", "voice_names",')
    stamp.write_text(wanted)
    return target


if __name__ == "__main__":
    print(make(sys.argv[1], sys.argv[2]))
