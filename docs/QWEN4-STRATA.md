# Qwen4-35B-A3B with STRATA: findings and plan (branch `llmplay_qwen4`)

Investigated 2026-12-08. STRATA read at commit `7f7dda3` (release v0.2.28, Qwen4 engine 0.1.76).

## The model
- [Qwen/Qwen4-35B-A3B](https://huggingface.co/Qwen/Qwen4-35B-A3B): Apache-2.0, 35 B parameters with about 3 B active per
  token, plus a 20 B n-gram table and an MTP draft layer; text and images; up to 1M tokens of context.
- 40 layers: 30 Gated DeltaNet (recurrent) and 10 sparse attention; 256 experts per layer, 8 + 1 used.
- Thinking is on by default: `reasoning_effort` xhigh, high (default), low, off.
- Recommended sampling: thinking `temp 1.0, top_p 0.95, top_k 20`; no thinking `temp 0.7, top_p 0.80, top_k 20,
  presence_penalty 1.5`.

## STRATA today
- [Niko1221/Strata](https://github.com/Niko1221/Strata): MIT, created 2026-09-24, very active (about 56k stars, 2.5k
  open items). Releases several times a week, so we must pin a version.
- Size: about 167k lines of C++/CUDA/HIP/SYCL/Metal engine (the Qwen4 part `engine/src/q4lite` alone about 48k), about
  75k lines of Python server, a Tauri + React desktop app and a terminal app.
- Idea: the card holds the always-used weights and the most used experts, RAM holds all experts (the processor computes
  the missing ones at the same time), the SSD/RAM holds the n-gram table.
- Qwen4 has its own engine, `strata-q4-lite`, with a **line protocol on stdin/stdout** (`--serve`): token ids in, token
  ids out (`GEN` ... `T id` ... `STAT`, `DONE`), `STOP`, `QUIT`; it reuses the conversation prefix by itself. It has **no
  tokenizer**: chat template, tool-call parsing and the HTTP APIs are the Python server's job.

## Can we rewrite it our way?
| Option | What it means | Verdict |
|---|---|---|
| **A. Their engine, our program** | Ship/download their prebuilt `strata-q4-lite`; write in C++ what their Python server does: Qwen4 tokenizer, chat template with thinking and tools, tool-call parser, protocol client. No Python. | **Recommended** |
| B. llama.cpp only | Our llama.cpp b12844 already knows `qwen4exp` and has `--spec-type draft-mtp`. Least work, but no STRATA placement. | Keep as second runner and as the speed baseline |
| C. Rewrite the engine | Tens of thousands of lines of hand-tuned CUDA, moving weekly. Needs Visual Studio 2022 and CUDA 13 (this PC has CUDA 11.8 only). | Not worth it |

Option A keeps llama.cpp for every other `.gguf` (Inkling, the uncensored builds, the visitors' model).

## Files (Hugging Face `strata-engine/Qwen4-35B-A3B-Strata`)
| File | Size | Note |
|---|---|---|
| Compact `.strata` | 11.49 GB | made for 12 GB cards; picks the original's next word 89.3 % of the time |
| Balanced `.strata` | 22.64 GB | made for 24 GB cards; 96.8 % |
| Ultra `.strata` | 28.08 GB | made for 32 GB cards; 97.6 % |
| PLE table Q4 / Q8 | 11.52 / 21.76 GB | one of them is required; stays in RAM or on the SSD |
| MTP `.strata` | 0.38 GB | draft file |
| Vision `.strata` | 0.89 GB | pictures (not yet measured by STRATA with these packs) |
| Engine, Windows CUDA 13 | 0.69 GB | `strata-q4-lite-0.1.76-windows-x86_64-cuda-cuda13.tar.gz` from the GitHub release |

This PC: RTX 3080 Ti 12 GB, 128 GB RAM (65 GB free at the time), 2.8 TB free on E:. E: is a **hard drive** (Seagate
20 TB), not NVMe: it does not change speed once the model is in RAM, but it slows loading.

## Speed settings to measure
Published by others, not measured here. RTX 4070 12 GB, Linux, Unsloth UD-Q4_K_XL:
no MTP 104 tok/s, MTP with 2 or 3 drafts 133 tok/s (+28 %; +32 % with thinking), 4 drafts no better. On text that repeats
the context (agent turns), suffix-lookup drafting without MTP was faster (about 300 against 240).

To sweep here, one change at a time: `--mtp` on/off, `--spec` 2/3/4, `--spec-min-p`, `--lookup`/suffix drafting,
`--kv int8|fp8|k8v4`, `--kv-resident`, `--prefill`, `--vram-reserve-mib`, pack Compact against Balanced, PLE Q4 against
Q8, and the same questions through llama.cpp with `draft-mtp`.

## Speed research (2026-12-08)

Other people's measurements, **none on an RTX 3080 Ti and none on an NVIDIA card under Windows**. Nothing here has been
run on this PC yet.

### What to try with STRATA, in this order
| # | Change | Reported effect | Cost / risk |
|---|---|---|---|
| 1 | MTP on, `--spec` 1, 2, 3 | RTX 3060 12 GB: 71 → 97 tok/s; RTX 4070: +28 % at 2–3 drafts, 4 no better | about 1 GB video memory |
| 2 | `--kv int8` (our default) against `fp16` | prompt reading +20–37 % on RTX cards (3060: 1430 → 1960 tok/s) | none seen |
| 3 | Suffix / lookup drafting, with and without MTP | on repeated text (code edits, agent turns) about 300 against 240 tok/s | none |
| 4 | Pack: Balanced against Ultra | fewer experts miss the card (see below) | another 22.6 GB download |
| 5 | Environment `STRATA_NV_Q4=1` (CUDA 13 package, driver 580.65+; here 621.01) | RTX 3060 decode with MTP 77 → 83 (+8 %), RTX 3090 +15 %, prompt +25 % | 2–3 GB more video memory, answers may differ slightly; `STRATA_NV_Q4_EXACT=1` keeps them identical |
| 6 | `--vram-reserve-mib`, expert usage profile, `--chunk` | not measured by others | none |

### Expect less than the headline numbers
The pack size matters most on 12 GB. One report ([issue 7953](https://github.com/Niko1221/Strata/issues/7953), RTX 3060
12 GB, Linux, STRATA 0.2.26): Compact with every expert on the card 62 tok/s; **Balanced with 37 % of experts in RAM
22.8 tok/s** (18–38). The videos' 97 tok/s was a 4-bit model on a different build. Ultra is larger than Balanced. The
same issue reports that a self-converted GGUF pack was far faster than the Balanced `.strata` pack (101.5 against about
10 tok/s on a 3070 Ti 16 GB); the maintainers have not confirmed it.

### llama.cpp as the second runner and baseline
| Setting | Reported effect |
|---|---|
| `--n-cpu-moe N` plus `--moe-cache-mib M` | the largest gain for a model bigger than the card: 3070 Ti 16 GB 21 → 48 tok/s; 4090 32 → 143 (best case, repeated prompt) |
| `-b 2048 -ub 2048` | prompt reading 157 → 394 tok/s |
| `--spec-type draft-mtp --spec-draft-n-max 1` or `2` | 4090: 158 without, 178 with 1, 170 with 2 |
| `--spec-type ngram-mod` | code edits 27 → 86 tok/s (Mac) |
| `-ctk f16 -ctv f16 -ub 1024` with MTP on RTX 30 | with `q8_0` and MTP the cache is converted on every call; 3060: about 40 → 53 tok/s in long chats ([issue 33776](https://github.com/ggml-org/llama.cpp/issues/33776)) |
| `-np 1`, n-gram table kept off the card (`-ot per_layer_token_embd=CPU`) | frees video memory |

Check the flag names against `llama-server --help` of our build before the sweep.

### Not usable here
RadixArk's DFlash2 drafter needs SGLang and the NVFP4 model; STRATA's DFlash2 path is for RTX 50 cards only.

### Other sources
[Unsloth guide](https://unsloth.ai/docs/models/qwen4),
[computingforgeeks (Ollama and llama.cpp on a 4090)](https://computingforgeeks.com/run-qwen4-35b-a3b-locally/),
[STRATA v0.2.28](https://github.com/Niko1221/Strata/releases/tag/v0.2.28), videos
[1](https://www.youtube.com/watch?v=hHgydmiZf4M) and [2](https://www.youtube.com/watch?v=IDbTaNZjEfA).

## Measured on this PC (2026-12-08)
RTX 3080 Ti 12 GB, Ryzen 9 5950X, 128 GB RAM, Windows 10, driver 621.01, engine 0.1.76, 64K context, int8 cache,
picture reader loaded. `tests/strata_bench.cpp`, greedy, one run per setting (repeats differ by up to about 15 %).
Columns: tokens per second for a free-text answer, for writing a program out again, and for reading a 14.6K prompt.

| Pack | Setting | Chat | Code | Read |
|---|---|---|---|---|
| Ultra | MTP 2 drafts, chunk 256 (old default) | 21.8 / 21.0 | 36.6 / 43.3 | 206 / 262 |
| Ultra | MTP off | 28.5 | 47.8 | 242 |
| Ultra | MTP 1 / 3 drafts | 23.6 / 17.3 | 43.2 / 41.3 | 244 / 270 |
| Ultra | fp16 cache / no picture reader | 20.4 / 17.2 | 43.6 / 37.4 | 255 / 243 |
| Ultra | lookup drafting with MTP / without | 17.6 / 28.9 | 32.9 / 48.3 | 266 / 248 |
| Ultra | chunk 1024 | 19.4 | 37.9 | 573 |
| Ultra | fast mode, MTP 2 | 32.0 | 62.3 | 313 |
| Ultra | fast, MTP off, chunk 256 / 1024 / 2048 | 32.2 / 31.5 / 30.8 | 51.1 / 50.1 / 48.9 | 324 / 996 / 1341 |
| Ultra | fast, MTP 2, chunk 1024 | 30.7 | 55.5 | 907 |
| Balanced | old default | 32.8 | 43.1 | 266 |
| Balanced | fast, MTP 2, chunk 256 | 42.2 | 84.4 | 432 |
| Balanced | fast, MTP off, chunk 1024 | 41.2 | 65.8 | 1527 |
| Balanced | fast, MTP 2, chunk 1024 | 39.1 | 75.5 | 1291 |
| Balanced | **fast, MTP 1, chunk 1024 (new default)** | **42.1** | **70.8** | **1286** |

### Compact (11.49 GB, fast mode)
| Setting | Chat | Code | Read | Experts on the card |
|---|---|---|---|---|
| MTP 1, chunk 1024 | 128.9 | 138.2 | 3023 | 56 % |
| MTP 1, chunk 256 | 128.2 | 168.3 | 1901 | 72 % |
| **MTP 2, chunk 256 (default for small packs)** | **122.9** | **192.1** | **1901** | 72 % |
| MTP off, chunk 1024 | 110.0 | 112.4 | 3735 | 73 % |
| MTP 1, chunk 1024, no picture reader | 121.0 | 161.4 | 2136 | 75 % |

Answers, thinking, tool call and picture reading were correct. Quality was not compared beyond that (STRATA's own
measure: Compact picks the original's next word 89 % of the time, Balanced 97 %). With `strata_chunk` and `strata_spec`
at 0 the app uses chunk 256 and 2 drafts for packs under 16 GiB, chunk 1024 and 1 draft for larger ones.

BIOS on this PC: PCIe 4.0 x16 and Resizable BAR are in use; memory runs at 3200 (kits rated 3600), not tried at 3600.

Through the app, after warming up, Balanced answered at 52–55 tok/s (tool calls, saved file, 99 % of the earlier chat
reused). Answers, thinking, tool calls and picture reading were correct in fast mode.

**Why the card does not reach its power limit:** only 20–30 % of the experts fit on it; the rest come from RAM over the
bus while the engine's one processor thread waits (`--threads` is ignored). 215–285 W while working. The share on the
card decides the speed, so a smaller pack is the main remaining lever.

**Not tried yet:** the 4-bit Unsloth GGUF the videos used (STRATA needs it converted with
their Python tools) and llama.cpp with its expert cache. Loading takes about 2 minutes each time; not investigated.
One picture took 12 s to encode in one run (1.2 s in another); watch it.

## ComfyUI, for comparison (2026-12-08): much slower
ComfyUI has no released Qwen4 support. Tried: the unfinished `qwen4` branch of Comfy-Org/ComfyUI (commit `c3cc46c`)
with its workflow `example_workflows/llm_qwen4_text_gen.json`, in a separate copy at
`E:\PROJECTS\DESKTOP\ComfyUI-Qwen4` (deleted after the test, with its converter and weights); weights
`slugger2333/Qwen4-35B-A3B-FP8-Abliterated` (56 GiB).

| | ComfyUI | STRATA Balanced | STRATA Compact |
|---|---|---|---|
| Answer, tok/s | **0.6** | 42 | 123 |
| Reading a 14.6K prompt, tok/s | 84 | 1286 | 1901 |

Needed to make it run at all (both in the copy only):
1. `convert_fp8.py`: the download scales its FP8 experts in 128x128 blocks, which ComfyUI cannot read; they were
   re-scaled to one scale per expert (relative error up to 2.7 %) and merged with tokenizer and config into one file.
2. The branch crashed at the third token: its layer prefetch copies the 20 GB n-gram table to the card. Fixed by
   marking the table host-only (`comfy/text_encoders/qwen4.py`, `comfy/model_prefetch.py`).

MTP "auto" made no real difference. **Why it is slow:** every token, the card receives the weights of every layer,
all 256 experts of each, although 8 or 9 are used (`bank_resident` in `comfy/text_encoders/llama.py`). Measured while
answering: about 33 GB/s into the card without pause, 1.7 s per token. STRATA keeps the much-used experts on the card
and sends only what a token needs. The first run was also slowed by reading from the hard drive (about 100 s a token
until the file was in RAM).

## Ideas to bring over
1. **Preview window** beside the chat: HTML, SVG, Markdown, tables and code the model makes, shown live in a sandbox,
   with resize, reload and full screen. File cards in the answer with **Open**.
2. **Monitor** page: tokens per second (prompt and answer), time to first token, draft acceptance, video memory, RAM.
3. **Context ring**: how full the context is and what fills it.
4. **OpenAI and Anthropic compatible API**, so coding tools can use the local model.
5. Qwen4's own thinking levels, and reuse of the conversation between turns.
6. Later candidates: plan and question cards, task tree and subagents, MCP client, auto-tune, "done" sound.

## Steps
1. Download engine and files (needs the owner's yes), run STRATA's engine by hand once.
2. `runner` interface in the app with two implementations: llama.cpp (as now) and STRATA.
3. C++: tokenizer, template, tool parser; tests against the reference `encoding_qwen4.py` outputs.
4. Speed sweep, pick defaults.
5. Preview window, monitor, then the API.
