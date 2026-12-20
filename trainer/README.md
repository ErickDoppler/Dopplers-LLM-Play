# Voice Trainer

A tray app that trains a voice with [liltts](https://github.com/skypro1111/liltts) on this computer's
NVIDIA card. Run `VoiceTrainer.exe` (build it with `build.bat`).

## Use

1. **Project folder**: everything one training produces. Different voices go in different folders.
2. **Recordings**: a folder with `train.jsonl`, `validation.jsonl`, `test.jsonl`; each line is
   `{"id", "text", "voice_id", "audio"}`, the audio path relative to the file, 24 kHz.
3. **Emotional set** (optional): a data folder already built by liltts (`scripts/build_emotion_data.sh`).
4. **Steps**: the defaults are the published ones.
5. **Start**. **Practice run** fills in a short English run on a small sample instead (far too
   short to make a usable voice).

The result is `output\voice.pt` in the project folder.

## Progress, pausing, closing

- Training runs in a separate background process. Closing the window only hides it in the tray;
  **Exit** asks whether to leave training running. Starting the app again shows the same run.
- **Pause** saves and stops; **Continue** goes on from there.
- After a crash or power cut, press **Continue**: the main stages save every 500 steps (a few
  minutes), so no more than that is redone.
- **Run only from .. to ..**: outside these hours the training saves and waits, then continues by
  itself. The hours may pass midnight and can be changed while it runs. The background process must
  be running (start it once) and the computer must be on; it is kept from sleeping meanwhile.
- Training needs about 11 GB of graphics memory, so unload the language model first. In scheduled
  runs it waits for the memory instead of stopping with an error.

## Hearing the voice

Double-click `listen.bat`, also while training runs. It takes the newest save (every 500 steps),
speaks a few sentences in three of the voices on the processor, and opens a page with the players.
Run it again later: the older samples stay on the page, so you can compare. To hear your own
sentence, give the project folder first: `listen.bat ..\training\my-voice "Good morning."`.

## English

liltts itself reads Ukrainian only. For `language=en` projects (the default) the app makes a copy of
it that reads English: `english/english.py` holds the reading rules, `english/make_code.py` makes the
copy. Words come from the CMU Pronouncing Dictionary (`dictionary=` in `tools.ini`, default
`dist/trial-train/cmudict/cmudict.dict`). `language=uk` in `project.ini` uses liltts unchanged.

Plain speech: unpack [LibriTTS-R](https://openslr.org/141/) (CC BY 4.0) and run
`python english/libritts.py <LibriTTS_R folder> <output folder>`, then give the output folder as
**Recordings**. A voice with emotions needs an emotional set, which does not exist for English yet.

The finished English voice cannot speak inside Dopplers LLM Play yet: the app needs the same
reading step.

## liltts v2

A project folder that holds a `v2.ini` is trained as liltts v2: the base voice starts from nothing and a
fourth audio part (the flow stage) is added. All keys are optional:

```
data=<the data folder of another project, to reuse its prepared recordings>
flow_steps=40000
frames=16000        frames in one batch of the base voice
adversarial_from=999999999   train the base voice without critics; the published recipe adds them at step 8000,
                    which does not fit 12 GB with 16000 frames and makes training crawl
vocoder=<file>      start the last audio stage from this vocoder instead of the published one
vocoder_size=512x8  its width and layers; the published one is 384x8
```

A run that has already saved cannot change `frames` or `adversarial_from`; liltts refuses to resume it.

No emotional set yet. The code is the `v2` branch of liltts (commit `cbd180b`, not merged when this was
written), unpacked to `dist/trial-liltts/code-v2`.

## Setup

`tools.ini` (optional, `key=value`) sets the places of the training environment. Defaults, relative
to the repository:

```
python=dist/trial-train/venv/Scripts/python.exe
code=dist/trial-liltts/code
checkpoints=dist/trial-train/ckpt/training
hf_home=dist/trial-train/hf
```

These are downloads, not part of the repository: a Python 3.12 environment with
`pip install -e "code[data,vocoder]"` and CUDA torch 2.9.1, the `training/` files of
`skypro1111/liltts` on Hugging Face, and `facebook/wav2vec2-lv-60-espeak-cv-ft` in `hf_home`.

`stages/` holds copies of two liltts scripts (Apache-2.0), changed so that they can be resumed.

## Using the finished English voice in the app

```
dist\trial-train\venv\Scripts\python.exe trainer\export_voice.py training\my-voice dist\MODEL\liltts-en "L1088=Emma (woman)" "L6147=Grace (woman)" "L6209=Jack (man)" "L8088=Henry (man)"
```

Each pair is a voice of the model and the name the app shows; "(man)" in the name makes it a man's voice. Copy the
`liltts-en` folder into the app's `MODEL` folder. The app reads English with `src/web/en-frontend.js`, which has to read a
text the same way as `english/english.py`.
