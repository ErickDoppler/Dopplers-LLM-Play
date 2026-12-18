---
language: en
license: mit
library_name: liltts
pipeline_tag: text-to-speech
tags:
  - liltts
  - onnx
---

# liltts English

An English voice model for [liltts](https://github.com/skypro1111/liltts). 247 voices, about 14 million parameters,
24 kHz mono, runs on the processor and in the browser. Code and instructions: **liltts-english** (add the link).

| file | for |
|---|---|
| `liltts-english.pt` | Python, and further training |
| `model.onnx` | ONNX Runtime, including in the browser |
| `voices.json` | sound symbols, limits, and the voices with their index and gender |
| `cmudict.dict.gz` | the pronunciation dictionary for the browser front end (`cmudict.LICENSE`) |

## How it was made

The Ukrainian base voice of [skypro1111/liltts](https://huggingface.co/skypro1111/liltts) (MIT) was trained further on
LibriTTS-R `train-clean-100`: about 42 hours of speech, 27,423 recordings. 104,000 steps for the base voice, then
20,000 and 20,000 for the two audio stages. The five base voices are removed from this file.

## Limits

- No emotions or style tags.
- English only.
- Words missing from the dictionary are read by simple spelling rules and can come out wrong.
- Quality differs between voices: readers with more recordings had more training. No listening test was made.

## Credits and use

- **LibriTTS-R** by Koizumi et al., [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), https://www.openslr.org/141/,
  made from LibriVox readings.
- **liltts** by skypro1111.
- **CMU Pronouncing Dictionary**, BSD 2-clause.

The voices are modelled on real people who read for LibriVox. They do not endorse this model. Do not use a voice to
pretend to be its reader or anyone else, or to mislead.
