# Dopplers LLM Play

A native Windows app that runs a language model on your own PC and chats with it, with picture input.
Main model: [Inkling-2-Mini](https://huggingface.co/ggml-org/Inkling-2-Mini-GGUF); any `.gguf` chat model can be used.
Engine: [llama.cpp](https://github.com/ggml-org/llama.cpp) (CUDA, Vulkan or CPU). No Python, no cloud.

> ## ⚠️ The app downloads gigabytes of data
> The program itself is small. On first start it offers to download the engine (65 MB), the model (17.6 GB), picture
> input (346 MB) and, on NVIDIA cards, the CUDA libraries (0.66 GB). Nothing is downloaded until you press the button.
> Downloads resume and are verified by checksum.

## Status: early (milestone 2)
Works now: download setup; chat with streaming answers, pictures and text files; saved chats with rename, groups,
fork and delete; two answers at a time with a queue; web access with HTTPS, users and anonymous visitors; a phone
layout with swipe menus.

Not yet: the file and build agent, context compression, Dopplers Bakery and 3D Curtain tools, the artifact list,
system tray. See [docs/SPEC.md](docs/SPEC.md).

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

## Web access
Off until you switch it on in **Setup and settings > Web access** (or in `DATA\settings.csv`).

1. Add users: **Manage users...**, or run `DATA\PlayUsers.exe` (add, set password, remove, enable, disable). Passwords are
   stored in `DATA\users.csv` as MD5 hashes. Changes work at once.
2. Choose **Browsers on this PC** or **Network and internet**, and a port (8443). Windows may ask to allow the app
   through the firewall.
3. Open the address shown in the dialog.

| Setting | Meaning | Default |
|---|---|---|
| `web` | `off`, `local` or `network` | off |
| `web_port` | port of the web access | 8443 |
| `web_tls` | HTTPS; `off` only works with `web=local`, for a reverse proxy or tunnel on this PC | on |
| `web_host` | domain name the proxy sends (needed with `web_tls=off`) | |
| `tls_pfx`, `tls_pfx_password` | your own certificate; empty = self-signed | |
| `anonymous` | visitors may chat without logging in | on |
| `anonymous_max_tokens` | longest answer for them | 8192 |
| `local_port` | port of the app's own window, this PC only | 8788 |

**What visitors get.** Anonymous: one chat that is never saved and disappears on reload, with attachments up to 10 MB.
Logged-in users: their own saved chats in `OUTPUT\<name>`. Neither can change settings, download models or touch files on
the PC; only the app's own window can.

**Using it from anywhere.** Forward the port on your router (or use a tunnel) to this PC. Before you do:
- A self-signed certificate makes browsers warn. Compare the fingerprint shown in the dialog, or better use a real
  certificate (`tls_pfx`) for your domain.
- Passwords never travel in the clear (the browser answers a one-time code with `MD5(code + MD5(password))`), and five
  wrong tries lock a name for five minutes. **MD5 itself is weak:** whoever gets `users.csv` can log in as any user in it
  and can crack short passwords quickly. Use long, unique passwords.
- Switch `anonymous` off unless you want strangers to use your processor and graphics card.
- Behind a reverse proxy all visitors share one address, so the per-address limits and the lockout apply to all of them
  together.

## Folders
```
DopplersLLMPlay.exe
DATA\     settings.csv, users.csv, PlayUsers.exe, engine (runtime\), logs\
MODEL\    .gguf files
OUTPUT\   chats and files, per user (default\, anonymous\, <user name>\)
```
Settings are in `DATA\settings.csv` (restart the app after editing it by hand), users in `DATA\users.csv`.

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
