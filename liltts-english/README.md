# liltts-english

English for [liltts](https://github.com/skypro1111/liltts) by skypro1111: a text front end (Python and JavaScript),
an installer that adds it to a copy of liltts, and a browser demo. The voice model is published separately.

- 247 voices, one for each LibriTTS-R reader used in training, named `L<reader id>`.
- **No emotions or style tags**: the English voices read plainly.
- English only. It is a second model next to the Ukrainian one, not one model for both.
- Mono, 24 kHz, runs on the processor.

Made and tested with liltts commit `679f22a`.

## Python

```
git clone https://github.com/skypro1111/liltts
python liltts-english/install.py liltts liltts-en
pip install -e liltts-en
liltts speak --checkpoint liltts-english.pt --text "Hello there." --voice L1088 --output hello.wav
liltts speak --checkpoint liltts-english.pt --text . --output . --list-voices
```

`liltts-english.pt` comes from the model page. `install.py` leaves your liltts folder as it is and writes a new one.
Use a separate Python environment: a copy made this way reads English and no longer Ukrainian.
On Windows set `PYTHONUTF8=1` first, or printing the sound symbols can fail.

## Browser

Put into `web/model/` the three files from the model page: `model.onnx`, `voices.json`, `cmudict.dict.gz`.
Put ONNX Runtime Web 1.20.1 (`ort.wasm.min.js`, `ort-wasm-simd-threaded.mjs`, `ort-wasm-simd-threaded.wasm`) into
`web/vendor/ort-1.20.1/`; liltts' own `web/fetch_assets.sh` fetches the same three files. Then serve the `web` folder
over `localhost` or HTTPS, for example `python -m http.server 8000 --directory web`.

In your own page: load `en-frontend.js`, call `EnFrontend.install(dictionaryText)` once, then
`EnFrontend.phonemize(text, symbols)`, which gives `ids` and `stress` for the model's `tokens` and `stress` inputs.
`web/worker.js` shows the whole call.

`english.py` and `en-frontend.js` must read a text the same way. Change both or neither.

## Training further

`libritts.py` makes the recording lists from [LibriTTS-R](https://www.openslr.org/141/). Training then follows the
liltts instructions in the installed copy; set the path of `facebook/wav2vec2-lv-60-espeak-cv-ft` as they describe.

## Licence and credits

- The code here: Apache-2.0 (`LICENSE`), Copyright 2026 Erick Doppler.
- liltts: skypro1111, Apache-2.0 code, MIT weights.
- `cmudict.dict`: the CMU Pronouncing Dictionary, BSD 2-clause (`cmudict.LICENSE`).
- Recordings the model learned from: LibriTTS-R by Koizumi et al., CC BY 4.0.
