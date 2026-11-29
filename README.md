# Dopplers LLM Play

A native Windows app that runs a language model on your own PC and chats with it, with picture input.
Main model: [Inkling-2-Mini](https://huggingface.co/ggml-org/Inkling-2-Mini-GGUF); any `.gguf` chat model can be used.
Engine: [llama.cpp](https://github.com/ggml-org/llama.cpp) (CUDA, Vulkan or CPU). No Python, no cloud.

> ## ⚠️ The app downloads gigabytes of data
> The program itself is small. On first start it offers to download the engine (65 MB), the model (17.6 GB), picture
> input (346 MB) and, on NVIDIA cards, the CUDA libraries (0.66 GB). Nothing is downloaded until you press the button.
> Downloads resume and are verified by checksum.

## Status: early (milestone 1)
Works now: download setup, chat with streaming answers, pictures and text files as attachments, saved chats,
two answers at a time with a queue, choice of backend, model and context size.

Not yet: users and web access, renaming / grouping / deleting chats, the file and build agent, context compression,
Bakery and 3D Curtain tools, system tray. See [docs/SPEC.md](docs/SPEC.md). The web server listens on this PC only.

## Requirements
- Windows 10 (1803 or newer) or 11, 64-bit.
- For Inkling-2-Mini: **32 GB RAM** and about 20 GB of free disk space.
- Optional GPU: NVIDIA (CUDA or Vulkan), AMD or Intel (Vulkan, integrated graphics included).
- [Microsoft Visual C++ runtime](https://aka.ms/vs/17/release/vc_redist.x64.exe) (for the engine) and the
  Microsoft Edge WebView2 Runtime (for the window; without it the chat opens in your browser). Most PCs have both.

## Measured speed
One desktop PC (RTX 3080 Ti 12 GB, Ryzen 9 5950X, 128 GB), Inkling-2-Mini IQ4_NL, tokens per second:

| Backend | Context | Speed |
|---|---|---|
| CUDA | 32 K | 12 - 14 |
| Vulkan | 32 K | about 10 |
| CPU (4 to 16 threads) | 8 K - 128 K | about 8 |

The model thinks before it answers, so a short reply can still take a while. Laptops with integrated graphics have
not been tested yet; their slower memory will make them slower than this.

## Folders
```
DopplersLLMPlay.exe
DATA\     settings.csv, engine (runtime\), logs\
MODEL\    .gguf files
OUTPUT\   chats and files, per user
```
Settings are in `DATA\settings.csv` (port, backend, context, threads, number of parallel answers).

## Command line
`DopplersLLMPlay.exe --serve [--port 8788]` runs without a window; the address with its access key is written to
`DATA\logs\url.txt`.

## Build from source
1. Toolchain in `c:\workenv`: w64devkit, cmake, ninja.
2. Unpack the NuGet package [Microsoft.Web.WebView2](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.4370.26)
   (a `.nupkg` is a zip file) into `third_party\webview2\`.
3. Run `build.bat`; the app is in `dist\`. Copy nothing else: the app downloads its engine itself.

## License
Free for **personal use**; **enterprise / organizational use requires a paid license of US$100 per workstation** that
launches the app. Source-available, not open source. See [LICENSE](LICENSE). llama.cpp (MIT), the WebView2 loader
(Microsoft's licence) and the models have their own terms.
