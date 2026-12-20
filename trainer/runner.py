"""Runs the voice training of one project, stage by stage, and writes status.ini for the window.

    python runner.py <project folder>

A project that holds a v2.ini is trained as liltts v2 (from scratch, with the flow stage); its keys, all
optional: data (prepared data of another project), flow_steps, frames (per batch of the base voice), adversarial_from,
vocoder (a vocoder file to start from instead of the published one) and vocoder_size (its WIDTHxLAYERS).

Every stage continues where it stopped, so this can be killed and started again at any time. A file
named PAUSE in the project folder makes it save and exit. With run hours set in project.ini
(schedule=1, run_from, run_to) it saves and waits outside them. Only one runner works at a time.
"""
import ctypes, json, os, re, subprocess, sys, time, traceback
from ctypes import wintypes
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPOSITORY = HERE.parent
MUTEX = "Local\\DopplersVoiceTrainerRunner"
# Steps per second (rows per second for the first two) measured on an RTX 3080 Ti; replaced by live speed.
RATES = {"prepare": 6.0, "align": 25.0, "base": 2.5, "emotion": 2.5, "head": 27.0, "flow": 8.0, "generator": 1.7, "attach": 0.2}
NAMES = {"prepare": "Prepare recordings", "align": "Match text to audio", "base": "Base voice",
         "emotion": "Emotional voices", "head": "Audio stage, part 1", "flow": "Audio stage, detail",
         "generator": "Audio stage, part 2",
         "attach": "Assemble the voice"}
ON_GPU = ("base", "emotion", "head", "flow", "generator")
FREE_MEMORY_NEEDED = 9000       # MiB
FREE_MEMORY_V2 = 8000           # its peak at 20000 frames a batch, measured; the default is 16000
CREATE_NO_WINDOW = 0x08000000


def read_ini(path):
    values = {}
    if Path(path).exists():
        for line in Path(path).read_text(encoding="utf-8-sig").splitlines():
            key, separator, value = line.partition("=")
            if separator and not key.startswith("#"):
                values[key.strip()] = value.strip()
    return values


def write_atomically(path, text):
    temporary = Path(str(path) + ".new")
    temporary.write_text(text, encoding="utf-8", newline="\n")
    for _ in range(50):                 # the window may be reading the old file at this instant
        try:
            os.replace(temporary, path)
            return
        except PermissionError:
            time.sleep(0.05)


def lines_of(path):
    try:
        with open(path, "rb") as handle:
            return handle.read().count(b"\n")
    except OSError:
        return 0


def tail(path, size=20000):
    try:
        with open(path, "rb") as handle:
            handle.seek(0, 2)
            handle.seek(max(0, handle.tell() - size))
            return handle.read().decode("utf-8", "replace")
    except OSError:
        return ""


def last_step(metrics):
    found = re.findall(r'"step": ?(\d+)', tail(metrics, 8000))
    return int(found[-1]) if found else 0


def minutes(text):
    hour, _, minute = text.partition(":")
    return (int(hour) * 60 + int(minute or 0)) % 1440


def in_hours(settings, now=None):
    """True when training may run: no schedule, or the clock is inside it (it may pass midnight)."""
    if settings.get("schedule") != "1":
        return True
    try:
        start, end = minutes(settings.get("run_from", "")), minutes(settings.get("run_to", ""))
    except ValueError:
        return True
    at = time.localtime() if now is None else now
    at = at.tm_hour * 60 + at.tm_min
    if start == end:
        return True
    return start <= at < end if start < end else at >= start or at < end


def die_with_me():
    """Put this process in a job whose processes all end when it ends, so no training is left orphaned."""
    class Basic(ctypes.Structure):
        _fields_ = [("a", ctypes.c_int64), ("b", ctypes.c_int64), ("LimitFlags", wintypes.DWORD),
                    ("c", ctypes.c_size_t), ("d", ctypes.c_size_t), ("e", wintypes.DWORD), ("f", ctypes.c_size_t),
                    ("g", wintypes.DWORD), ("h", wintypes.DWORD)]

    class Extended(ctypes.Structure):
        _fields_ = [("basic", Basic), ("io", ctypes.c_uint64 * 6), ("memory", ctypes.c_size_t * 4)]

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateJobObjectW.restype = wintypes.HANDLE
    kernel.GetCurrentProcess.restype = wintypes.HANDLE
    kernel.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    kernel.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    job = kernel.CreateJobObjectW(None, None)
    limits = Extended()
    limits.basic.LimitFlags = 0x2000    # kill on job close
    kernel.SetInformationJobObject(job, 9, ctypes.byref(limits), ctypes.sizeof(limits))
    kernel.AssignProcessToJobObject(job, kernel.GetCurrentProcess())
    return job


class Failed(Exception):
    pass


class Paused(Exception):
    pass


class Training:
    def __init__(self, project):
        self.project = Path(project).resolve()
        self.settings = read_ini(self.project / "project.ini")
        tools = read_ini(HERE / "tools.ini")

        def place(key, default):
            value = Path(tools.get(key, default))
            return value if value.is_absolute() else REPOSITORY / value

        self.python = place("python", "dist/trial-train/venv/Scripts/python.exe")
        self.code = place("code", "dist/trial-liltts/code")
        self.checkpoints = place("checkpoints", "dist/trial-train/ckpt/training")
        self.hf_home = place("hf_home", "dist/trial-train/hf")
        self.language = self.settings.get("language", "en")
        self.cmudict = place("dictionary", "dist/trial-train/cmudict/cmudict.dict")
        self.english_code = place("english_code", "dist/trial-train/code-en")
        self.v2 = (self.project / "v2.ini").exists()
        self.new = read_ini(self.project / "v2.ini")
        if self.v2:
            self.code = place("code_v2", "dist/trial-liltts/code-v2")
            self.english_code = place("english_code_v2", "dist/trial-train/code-en-v2")
        self.vocoder = Path(self.new["vocoder"]) if self.new.get("vocoder") else self.checkpoints / "vocoder.pt"
        self.vocoder_size = self.new.get("vocoder_size") or "384x8"
        self.log_path = self.project / "log.txt"
        self.halt = self.project / "PAUSE"
        self.data = Path(self.new["data"]) if self.new.get("data") else self.project / "data"
        self.recordings = Path(self.settings.get("recordings", "") or self.project / "recordings")
        emotional = self.settings.get("emotional", "")
        self.emotional = Path(emotional) if emotional else None
        self.progress = {}              # stage -> [done, total]
        self.states = {}
        self.current, self.speed, self.message = "", 0.0, ""
        self.stages = (["prepare", "align", "base"] + (["emotion"] if self.emotional else []) + ["head"]
                       + (["flow"] if self.v2 else []) + ["generator", "attach"])

    def hours_open(self):
        """Read anew each time, so the hours can be changed while training runs."""
        settings = read_ini(self.project / "project.ini")
        self.run_from = settings.get("run_from", "")
        return in_hours(settings)

    def stop_requested(self):
        """'pause' from the window, 'schedule' when the run hours are over, otherwise None."""
        if self.halt.exists():
            return "schedule" if self.halt.read_text(errors="replace").startswith("schedule") else "pause"
        if not self.hours_open():
            self.halt.write_text("schedule\n")          # the training saves and exits when it sees this
            return "schedule"
        return None

    def number(self, key, default):
        try:
            return max(0, int(self.settings.get(key, "")))
        except ValueError:
            return default

    # ---- what is already there ------------------------------------------------------

    def check(self):
        if self.v2 and self.emotional:
            raise Failed("A v2 project cannot take an emotional set yet; leave that field empty.")
        published = self.vocoder if self.v2 else "base/last.pt"      # v2 learns its base voice from scratch
        for path, what in ((self.python, "the training environment"), (self.code / "src/liltts", "the liltts code"),
                           (self.checkpoints / published, "the published checkpoints"),
                           (self.checkpoints / "base/config.json", "the base configuration")):
            if not path.exists():
                raise Failed(f"Missing {what}: {path}  (set the paths in {HERE / 'tools.ini'})")
        if self.language == "en":
            if not self.cmudict.is_file():
                raise Failed(f"English needs the pronunciation dictionary: {self.cmudict}")
            sys.path.insert(0, str(HERE / "english"))
            import make_code
            self.code = make_code.make(self.code, self.english_code)     # a copy that reads English
        for split in ("train", "validation", "test"):
            if not (self.recordings / f"{split}.jsonl").is_file():
                raise Failed(f"The recordings folder needs train.jsonl, validation.jsonl and test.jsonl: {self.recordings}")
        if self.emotional:
            for name in ("annotations/train.jsonl", "annotations/validation.jsonl", "annotations/test.jsonl",
                         "styles.json", "focus.json"):
                if not (self.emotional / name).is_file():
                    raise Failed(f"The emotional set lacks {name}: build it with liltts first ({self.emotional})")

    def configuration(self):
        """The base configuration plus the voices named in the recordings; fixed once written."""
        base = json.loads((self.checkpoints / "base/config.json").read_text(encoding="utf-8"))
        named = []
        for split in ("train", "validation", "test"):
            with open(self.recordings / f"{split}.jsonl", encoding="utf-8") as handle:
                for line in handle:
                    if line.strip():
                        voice = json.loads(line).get("voice_id")
                        if voice and voice not in named:
                            named.append(voice)
        if not named:
            raise Failed("The recordings lists are empty.")
        self.main_voice = named[0]
        self.old_voices = [] if self.v2 else list(base["voice_names"])
        if self.v2:
            base.update(text_loops=3, prosody_loops=3, acoustic_voices=True)
        base["voice_names"] = self.old_voices + [v for v in named if v not in self.old_voices]
        if self.language == "en":
            symbols = subprocess.run([str(self.python), "-c", "from liltts.text import SYMBOLS; print(len(SYMBOLS))"],
                                     capture_output=True, text=True, env=self.environment(),
                                     creationflags=CREATE_NO_WINDOW)
            if symbols.returncode:
                raise Failed("The English code does not load: " + symbols.stderr.strip()[-300:])
            base["symbol_count"] = int(symbols.stdout)
        self.new_voices = base["voice_names"][len(self.old_voices):]
        path = self.project / "config.json"
        if path.exists():
            stored = json.loads(path.read_text(encoding="utf-8"))
            if stored["voice_names"] != base["voice_names"]:
                raise Failed("The voices in the recordings changed since this project started. Make a new project.")
        else:
            write_atomically(path, json.dumps(base, indent=1))
        return path

    def acoustic_target(self, stage):
        target = self.first_step() + self.number("base_steps", 125000 if self.v2 else 104000)
        return target if stage == "base" else target + self.number("emotion_steps", 104000)

    def first_step(self):
        return 0 if self.v2 else 104000             # v1 continues the published checkpoint, at this step

    def measure(self):
        """Fill self.progress from the files on disk."""
        rows = sum(lines_of(self.recordings / f"{s}.jsonl") for s in ("train", "validation", "test"))
        prepared = sum(lines_of(self.data / "features" / f"{s}{kind}.jsonl")
                       for s in ("train", "validation", "test") for kind in ("", ".rejected"))
        self.progress["prepare"] = [min(prepared, rows), rows]
        aligned = self.data / "annotations/summary.json"
        self.progress["align"] = [rows if aligned.exists() else self.progress.get("align", [0])[0], rows]
        first = self.first_step()
        for stage in ("base", "emotion"):
            if stage not in self.stages:
                continue
            added = self.acoustic_target(stage) - first
            done = last_step(self.project / "runs" / stage / "metrics.jsonl")
            self.progress[stage] = [min(max(0, done - first), added), added]
            first = self.acoustic_target(stage)
        flow = (("flow", 40000, "flow_steps"),) if self.v2 else ()
        for stage, default, name in (("head", 20000, "head_steps"), ("generator", 20000, "generator_steps")) + flow:
            total = self.number(name, default) if stage != "flow" else int(self.new.get(name) or default)
            saved = read_ini(self.project / "runs" / stage / "progress.ini")
            done = int(saved.get("step", 0))
            live = re.findall(r'"progress": (\d+)', tail(self.project / "runs" / stage / "stage.log", 4000))
            if live and stage == self.current:
                done = max(done, int(live[-1]))
            self.progress[stage] = [min(done, total), total]
        self.progress["attach"] = [1 if (self.project / "output/voice.pt").exists() else 0, 1]

    # ---- status for the window ------------------------------------------------------

    def status(self, state):
        total = spent = remaining = 0.0
        for stage in self.stages:
            done, goal = self.progress.get(stage, [0, 1])
            rate = self.speed if stage == self.current and self.speed > 0 else RATES[stage]
            total += goal / RATES[stage]
            spent += min(done, goal) / RATES[stage]
            remaining += max(0, goal - done) / rate
        lines = [f"state={state}", f"stage={NAMES.get(self.current, '')}",
                 f"percent={int(1000 * spent / total) if total else 0}", f"left={int(remaining)}",
                 f"speed={self.speed:.2f}", f"message={self.message}", f"count={len(self.stages)}"]
        for index, stage in enumerate(self.stages):
            done, goal = self.progress.get(stage, [0, 1])
            word = self.states.get(stage, "done" if goal and done >= goal else "waiting")
            lines.append(f"stage{index}={NAMES[stage]}|{done}|{goal}|{word}")
        write_atomically(self.project / "status.ini", "\n".join(lines) + "\n")

    def say(self, text):
        with open(self.log_path, "a", encoding="utf-8") as handle:
            handle.write(f"{time.strftime('%Y-%m-%d %H:%M:%S')}  {text}\n")

    # ---- running a command ----------------------------------------------------------

    def environment(self):
        env = {k: v for k, v in os.environ.items() if k.upper() not in ("PYTHONHOME", "PYTHONPATH")}
        env.update(PYTHONPATH=os.pathsep.join(str(p) for p in (HERE / "shim", self.code / "src", self.code / "scripts")),
                   HF_HOME=str(self.hf_home), HF_HUB_OFFLINE="1", PYTHONUTF8="1", PYTHONUNBUFFERED="1",
                   LILTTS_AUTO_STRESS="0", LILTTS_CMUDICT=str(self.cmudict))
        return env

    def run(self, stage, arguments, watch=None, can_kill=False):
        """One command; its output goes to the stage's log. Kill-safe commands are stopped by killing them."""
        folder = self.project / "runs" / stage
        log = folder.parent / f"{stage}.log" if stage in ("base", "emotion") else folder / "stage.log"
        log.parent.mkdir(parents=True, exist_ok=True)
        with open(log, "ab") as out:
            process = subprocess.Popen([str(self.python), "-W", "ignore", *map(str, arguments)], stdout=out,
                                       stderr=subprocess.STDOUT, env=self.environment(), cwd=str(self.project),
                                       creationflags=CREATE_NO_WINDOW)
            shown = 0
            while process.poll() is None:
                time.sleep(1)
                if watch:
                    watch(log)
                self.measure()
                paused = self.stop_requested()
                self.message = {"pause": "Saving, then stopping...",
                                "schedule": "Run hours are over; saving..."}.get(paused, "")
                self.status("running")
                if paused and can_kill:
                    process.kill()
                    process.wait()
                    raise Paused()
                if time.time() - shown > 60:
                    shown = time.time()
                    done, goal = self.progress[stage]
                    self.say(f"{NAMES[stage]}: {done} of {goal}" + (f", {self.speed:.2f} per second" if self.speed else ""))
        if process.returncode != 0:
            for line in tail(log, 3000).strip().splitlines()[-8:]:
                self.say("   " + line)
            raise Failed(f"{NAMES[stage]} stopped with an error; details in {log}")
        if self.halt.exists():
            raise Paused()

    # ---- the stages -----------------------------------------------------------------

    def prepare(self, config):
        for split in ("train", "validation", "test"):
            self.run("prepare", ["-m", "liltts", "prepare", "--inputs", self.recordings / f"{split}.jsonl",
                                 "--output", self.data / "features", "--split", split, "--config", config,
                                 "--workers", min(16, os.cpu_count() or 1), "--resume"], can_kill=True)

    def align(self, config):
        if (self.data / "annotations/summary.json").exists():
            return

        def watch(log):
            found = re.findall(r"(\w+): (\d+) of (\d+) rows aligned", tail(log, 4000))
            if found:
                split, done, _ = found[-1]
                before = {"train": [], "validation": ["train"], "test": ["train", "validation"]}.get(split, [])
                earlier = sum(lines_of(self.data / "features" / f"{s}.jsonl") for s in before)
                self.progress["align"] = [earlier + int(done), self.progress["align"][1]]

        arguments = ["-m", "liltts", "annotate", "--features", self.data / "features",
                     "--output", self.data / "annotations", "--source-revision", "trainer", "--config", config, "--resume"]
        if self.settings.get("relaxed_alignment") == "1":
            arguments += ["--weak-sound-share-limit", 1, "--lowest-symbol-probability", 0, "--lowest-vowel-voicing", 0,
                          "--longest-sound-frames", 3000, "--slowest-sounds-per-second", 0,
                          "--fastest-sounds-per-second", 1000]
        self.run("align", arguments, watch, can_kill=True)

    def acoustic(self, stage, config):
        target = self.acoustic_target(stage)
        run = self.project / "runs" / stage
        saved = run / "last.pt"
        if run.exists() and not saved.exists() and any(run.iterdir()):
            run.rename(run.with_name(f"{stage}.unsaved-{int(time.time())}"))     # stopped before its first save
        data = self.data if stage == "base" else self.emotional
        if stage == "emotion":
            config = data / "config.json" if (data / "config.json").exists() else config
        arguments = ["-m", "liltts", "train", "--train", data / "annotations/train.jsonl",
                     "--validation", data / "annotations/validation.jsonl", "--config", config, "--output", run,
                     "--steps", target, "--halt-file", self.halt,
                     "--checkpoint-every", 500, "--report-every", 20, "--time-limit", 100000000]
        if self.v2:                                  # the published v2 recipe, in batches that fit 12 GB
            arguments += ["--frames-per-batch", int(self.new.get("frames") or 16000), "--batch-rows-limit", 64,
                          "--learning-rate", "4e-4", "--max-parameters", 6000000, "--bf16", "--lazy-checks",
                          "--milestone-every", 20000]
            if self.new.get("adversarial_from"):     # the step the critics join at; huge: never
                arguments += ["--adversarial-from", int(self.new["adversarial_from"])]
        else:
            arguments += ["--loss-weights", '{"loudness_variation": 2}']
        if stage == "emotion":
            arguments += ["--styles", data / "styles.json", "--focus", data / "focus.json"]
            if (data / "strengths.json").exists():
                arguments += ["--strengths", data / "strengths.json"]
        if saved.exists():
            arguments += ["--resume", saved]
        elif not self.v2:
            origin = self.checkpoints / "base/last.pt" if stage == "base" else self.project / "runs/base/last.pt"
            arguments += ["--start-from", origin, "--other-data"]
            voices = json.loads(Path(config).read_text(encoding="utf-8"))["voice_names"]
            before = self.old_voices if stage == "base" else json.loads(
                (self.project / "config.json").read_text(encoding="utf-8"))["voice_names"]
            if len(voices) > len(before):
                arguments += ["--new-voices-from", before[0]]

        def watch(log):
            found = re.findall(r'"steps_per_second": ?([0-9.]+)', tail(run / "metrics.jsonl", 4000))
            self.speed = float(found[-1]) if found else 0.0

        self.run(stage, arguments, watch)
        if last_step(run / "metrics.jsonl") < target:
            raise Failed(f"{NAMES[stage]} ended before step {target}.")

    def audio_inputs(self):
        stage = "emotion" if self.emotional else "base"
        return self.project / "runs" / stage / "inference.pt", self.emotional or self.data

    def speed_of(self, log):
        found = re.findall(r'"progress": \d+, "steps_per_second": ([0-9.]+)', tail(log, 4000))
        self.speed = float(found[-1]) if found else 0.0

    def head(self):
        model, data = self.audio_inputs()
        arguments = [HERE / "stages/head.py", model, data, self.project / "runs/head",
                     "--vocoder", self.vocoder,
                     *(["--head-prosody", "own", "--bf16"] if self.v2 else ["--init", self.checkpoints / "head.pt"]),
                     "--steps", self.number("head_steps", 20000), "--halt-file", self.halt]
        if (data / "strengths.json").exists():
            arguments += ["--strengths", data / "strengths.json"]
        self.run("head", arguments, self.speed_of)

    def flow(self):
        model, data = self.audio_inputs()
        self.run("flow", [HERE / "stages/flow.py", model, data, self.project / "runs/flow",
                          "--mu", self.project / "runs/head/head.pt", "--small", "--steps", int(self.new.get("flow_steps") or 40000),
                          "--halt-file", self.halt], self.speed_of)

    def generator(self):
        model, data = self.audio_inputs()
        with open(data / "annotations/train.jsonl", encoding="utf-8") as handle:
            voice = json.loads(handle.readline()).get("speaker") or self.main_voice
        arguments = [HERE / "stages/generator.py", model, data, self.project / "runs/generator",
                     *(["--flow", self.project / "runs/flow/flow.pt", "--head-prosody", "own", "--bf16"] if self.v2
                       else ["--head", self.project / "runs/head/head.pt"]), "--vocoder", self.vocoder_size,
                     "--vocoder-init", self.vocoder, "--critics", self.checkpoints / "vocoder-critics.pt",
                     "--mrd", 0.5 if self.v2 else 0.1, "--ssim", 0 if self.v2 else 1, "--gvar", 0 if self.v2 else 0.5,
                     "--lr", "1e-4",
                     "--steps", self.number("generator_steps", 20000), "--voice", voice, "--halt-file", self.halt]
        if (data / "strengths.json").exists():
            arguments += ["--strengths", data / "strengths.json"]
        styles = json.loads((data / "styles.json").read_text(encoding="utf-8")) if (data / "styles.json").exists() else {}
        if not styles:
            arguments += ["--tags", ""]
        self.run("generator", arguments, self.speed_of)

    def attach(self):
        model, _ = self.audio_inputs()
        self.run("attach", [self.code / "scripts/attach_generator.py", "--model", model,
                            *(["--flow", self.project / "runs/flow/flow.pt"] if self.v2
                              else ["--head", self.project / "runs/generator/head.pt"]),
                            "--vocoder", self.project / "runs/generator/vocoder.pt",
                            "--output", self.project / "output/voice.pt"], can_kill=True)

    # ---- the whole job --------------------------------------------------------------

    def memory_needed(self):
        return FREE_MEMORY_V2 if self.v2 else FREE_MEMORY_NEEDED

    def graphics_free(self):
        try:
            out = subprocess.run(["nvidia-smi", "--query-gpu=memory.free", "--format=csv,noheader,nounits"],
                                 capture_output=True, text=True, timeout=30, creationflags=CREATE_NO_WINDOW).stdout
            return int(out.split()[0])
        except (OSError, ValueError, IndexError, subprocess.SubprocessError):
            raise Failed("No NVIDIA graphics card answered (nvidia-smi).")

    def wait(self, state, message):
        """One idle second in a schedule: shows why, and leaves on Pause or when the hours end."""
        self.message, self.speed = message, 0.0
        self.status(state)
        time.sleep(1)

    def wait_for_hours(self):
        self.say(f"Waiting until {self.run_from} to continue.")
        while not self.hours_open():
            if self.halt.exists() and not self.halt.read_text(errors="replace").startswith("schedule"):
                raise Paused()
            self.halt.unlink(missing_ok=True)
            if self.current:
                self.states[self.current] = "waiting"
            self.wait("waiting", f"Waiting until {self.run_from}. Everything is saved.")
        self.halt.unlink(missing_ok=True)

    def wait_for_memory(self, free):
        """In a schedule nobody may be at the computer: try again instead of giving up."""
        self.say(f"Only {free} MB of graphics memory is free; waiting for the card.")
        next_look = 0
        while free < self.memory_needed():
            if self.stop_requested():
                raise Paused()
            if time.time() >= next_look:
                free, next_look = self.graphics_free(), time.time() + 60
            self.wait("waiting", f"Waiting for the graphics card ({free} MB free). Close the language model.")

    def work(self):
        self.measure()
        self.status("running")
        self.check()
        config = self.configuration()
        self.measure()
        for stage in self.stages:
            done, goal = self.progress[stage]
            finished = self.states.get(stage) == "done" or (goal and done >= goal)
            if stage in ("prepare", "align"):
                finished = (self.data / "annotations/summary.json").exists()
            if stage in ("head", "flow", "generator"):
                result = {"flow": "flow.pt", "generator": "vocoder.pt"}.get(stage, "head.pt")
                finished = finished and (self.project / "runs" / stage / result).exists()
            if finished:
                self.states[stage] = "done"
                continue
            self.current, self.speed = stage, 0.0
            if self.stop_requested():
                raise Paused()
            if stage in ON_GPU:
                free = self.graphics_free()
                if free < self.memory_needed() and read_ini(self.project / "project.ini").get("schedule") == "1":
                    self.wait_for_memory(free)
                elif free < self.memory_needed():
                    raise Failed(f"Only {free} MB of graphics memory is free. Close the language model and other "
                                 f"programs that use the graphics card, then press Start.")
            self.states[stage] = "running"
            self.say(f"--- {NAMES[stage]}")
            self.status("running")
            if stage in ("prepare", "align"):
                getattr(self, stage)(config)
            elif stage in ("base", "emotion"):
                self.acoustic(stage, config)
            else:
                getattr(self, stage)()
            self.states[stage] = "done"
            self.measure()
            self.say(f"{NAMES[stage]}: finished")
        self.current, self.speed = "", 0.0


def main():
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    mutex = kernel.CreateMutexW(None, False, MUTEX)
    if ctypes.get_last_error() == 183:          # already exists: a runner is working
        return 3
    job = die_with_me()
    write_atomically(HERE / "active.txt", str(Path(sys.argv[1]).resolve()))   # so the window finds this run again
    kernel.SetThreadExecutionState(0x80000001)  # keep the computer awake while this runs
    training = Training(sys.argv[1])
    try:
        training.say("Started")
        training.measure()
        while True:
            try:
                if not training.hours_open():
                    training.wait_for_hours()
                training.work()
                break
            except Paused:
                if training.stop_requested() != "schedule" or training.hours_open():
                    raise
                training.measure()
                training.wait_for_hours()           # then every finished stage is skipped and work goes on
        training.message = f"The voice is ready: {training.project / 'output' / 'voice.pt'}"
        training.say(training.message)
        training.status("done")
    except Paused:
        training.halt.unlink(missing_ok=True)
        if training.current:
            training.states[training.current] = "paused"
        training.measure()
        training.message = "Paused. Everything is saved."
        training.say(training.message)
        training.status("paused")
    except Exception as error:
        if not isinstance(error, Failed):
            training.say(traceback.format_exc())
        training.states[training.current] = "error"
        training.message = str(error).replace("\n", " ")
        training.say("ERROR: " + training.message)
        training.status("error")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
