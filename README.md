# Dopplers LLM Play

A native Windows app that runs a language model on your own PC and chats with it, with picture input.
Models: **Qwen4-35B-A3B** (the main one) and [Inkling-2-Mini](https://huggingface.co/ggml-org/Inkling-2-Mini-GGUF), run by
[STRATA](https://github.com/Niko1221/Strata) on **NVIDIA RTX graphics cards**. No Python, no cloud.

## ⚠️ $\color{red}{\textbf{DISCLAIMER: READ BEFORE USE}}$ ⚠️

> [!CAUTION]
> ⚠️ **Neither the creator of this app nor any organization or person whose code, models, tools or services it uses, or
> that helped to make it (listed below), bears any responsibility, legal or moral, for any damage of any kind arising
> from the use of this app or its components, to the maximum extent permitted by law.**
>
> ⚠️ **This app has no content safety mechanisms of its own. It does not filter or check what you ask or what the models
> produce: it is only a wrapper around the capabilities the models provide, and some of the models it offers have had
> their refusals removed. The permission questions before actions on your PC do not guarantee safety. Results can be
> wrong, harmful or illegal.**
>
> ⚠️ $\color{red}{\textbf{USE IT AT YOUR OWN RISK.}}$ ⚠️
>
> * ⚠️ $\color{red}{\textbf{Mind your prompts, to avoid causing damage.}}$
> * ⚠️ $\color{red}{\textbf{Never use this app against other people or organizations.}}$
> * ⚠️ $\color{red}{\textbf{Check results before relying on them.}}$
> * ⚠️ $\color{red}{\textbf{Read every command before you allow it.}}$
> * ⚠️ $\color{red}{\textbf{With web access open, you answer for its use.}}$
> * ⚠️ $\color{red}{\textbf{Obey the law and all model and tool licenses.}}$
> * ⚠️ $\color{red}{\textbf{The end user alone is to blame for any damage.}}$
>
> **Sources of code, models, tools and services:**
> [ggml-org](https://github.com/ggml-org) (model files) ·
> [leejet](https://github.com/leejet/stable-diffusion.cpp) (stable-diffusion.cpp) ·
> Microsoft (WebView2, Windows) · NVIDIA (CUDA libraries) · Thinking Machines Lab (Inkling-2-Mini) ·
> AtomicChat, Abiray, OpenUncensored and nokeepai (uncensored model builds) ·
> Niko1221 (STRATA engine) · Qwen (Qwen4-35B-A3B) · SC117 (uncensored Qwen4 builds) ·
> Stability AI (Stable Diffusion XL) · madebyollin (SDXL VAE) ·
> [Dopplers Bakery](https://github.com/ErickDoppler/Dopplers-Bakery) and
> [Doppler's 3D Curtain](https://github.com/ErickDoppler/Dopplers-3D-Curtain), with the models and components they use
> (among them Krea, Qwen, Stability AI and Lightricks) ·
> Anthropic (Claude, which helped write the code) · GitHub and Hugging Face (hosting and downloads) ·
> DuckDuckGo (web search) · and every other author and contributor of these components.
> Naming them here does not mean they are affiliated with this app or endorse it.

> ## ⚠️ The app downloads gigabytes of data
> The program itself is small. On first start it asks you to download everything for your graphics card: about 41 GB
> (3060), 62 GB (4080) or 88 GB (5090). Nothing is downloaded until you press the button. Downloads resume and are
> verified by checksum.

## Status: 0.8.0, STRATA only
Release 0.6.0 is the last one that also ran llama.cpp (any `.gguf`, CPU, Vulkan): use it for PCs without an NVIDIA card.
Tested on one PC (RTX 3080 Ti): chat, thinking, file tools, picture input (standard model), and the uncensored AtomicChat
and Abiray builds. With less than 24 GB of graphics memory Inkling reads pictures on the processor. See [docs/SPEC.md](docs/SPEC.md).

## Install
1. Download `DopplersLLMPlay-<version>-win64.zip` from the **Releases** page and unpack it anywhere you can write to.
2. Run `DopplersLLMPlay.exe`. The program is not signed, so Windows may warn about an unknown publisher.
3. On the first start the app asks you to download everything: choose your graphics card (3060, 4080 or 5090) and press
   the button (about 41, 62 or 88 GB). Nothing is downloaded before that.

**Tray.** Closing or minimising the window keeps the app in the system tray with nothing on the taskbar; click the icon
to open it, right-click to exit (or change what the close button does in Settings > General). The icon shows a green dot
while it works, amber when it waits for your answer and red when the model could not start. `--tray` starts it hidden.

## Other models, and switching
**Settings > Models > Downloads > Other downloads** offers Inkling-2-Mini (about 18 GB, with its own engine; a PC that
cannot run Qwen4 gets it ticked on the first start instead) and three third-party **uncensored** builds of it: Abiray
(IQ4_NL, 14.9 GB), AtomicChat (Q4_K, 16.5 GB) and nokeepai Unbound v3.1 (Q4_K_M, 17.8 GB, not run here). The picture
input file serves all of them. Their refusals are removed, so they also follow harmful requests; neither Thinking
Machines Lab nor this app has made or checked them. Nothing is selected for you.


## Qwen4-35B-A3B (NVIDIA cards)
In **Settings > Models > Downloads** tick one size; the engine and the shared files are ticked with it, and the button
shows the total. Nothing else has to be installed or copied.

| Size | Model file | Speed on an RTX 3080 Ti 12 GB (chat) | Picks the same next word as the original* |
|---|---|---|---|
| Compact | 11.5 GB | about 120 tokens per second | 89 % |
| Balanced | 22.6 GB | about 42 (52-55 in the app once warmed up) | 97 % |
| Ultra | 28.1 GB | about 31 | not listed here |

\* STRATA's own measure; not checked by this app.

- The first size also brings the STRATA engine (0.7 GB) and shared files (23 GB).
- Needs an NVIDIA RTX card (20 series or newer) with driver **580.65 or newer**, about **64 GB of RAM**, and an SSD is
  strongly advised. Measured only on the PC above. Without such a driver these downloads are not offered.
- Loading takes about two minutes from a hard drive.
- All three are third-party **uncensored** builds (SC117): refusals are removed, so they also follow harmful requests.
  Neither Qwen nor this app has made or checked them.
- If you have not chosen a model, an installed Qwen4 becomes the one that is used.

Details and measurements: [docs/QWEN4-STRATA.md](docs/QWEN4-STRATA.md).

## Switching models
With more than one model in `MODEL`, a list at the top of the app's window switches between them (when no task is
running).

**The visitors' model.** **Settings > Web access > Their model** chooses what answers anonymous visitors: by default the
standard Inkling-2-Mini when it is there (so switching your own model does not hand it to strangers), "the same as
yours", or any model file. Logged-in users get your model. One model is loaded at a time, so when the two differ the app
loads again at each change between you and a visitor, which can take minutes; you and logged-in users go first.

## Requirements
- Windows 10 (1803 or newer) or 11, 64-bit.
- **An NVIDIA RTX graphics card** (20 series or newer) with a current driver (580.65 or newer; Inkling also has a build
  for older CUDA 12 drivers, untested). Without one the language models do not run.
- For Inkling-2-Mini: **32 GB RAM** and about 20 GB of free disk space. For Qwen4 see above (about 64 GB RAM,
  35 to 52 GB of disk space).
- The Microsoft Edge WebView2 Runtime (for the window; without it the chat opens in your browser). The built-in image
  generator's Microsoft Visual C++ runtime files come with the app.

## Measured speed
One desktop PC (RTX 3080 Ti 12 GB, Ryzen 9 5950X, 128 GB), tokens per second of an answer:

| Model | Chat | After a 17 K token input |
|---|---|---|
| Inkling-2-Mini uncensored IQ4_NL (Abiray) | about 60 | about 32 |
| the same file on llama.cpp (release 0.6.0) | about 40 | about 38 |
| Qwen4 Compact / Balanced / Ultra | about 120 / 42 / 31 | |

One answer is made at a time; others wait their turn. The models think before they answer, so a short reply can still
take a while.

## Web access
Off until you switch it on in **Settings > Web access** (or in `DATA\settings.csv`).

1. Add users: **Settings > Users**, or run `DATA\PlayUsers.exe` (add, set password, remove, enable, disable). Passwords are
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
| `anonymous_model` | their model: empty = standard Inkling-2-Mini when there, `same`, or a model file | |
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

## The assistant on your PC
In the app's own window (never over the web) the assistant can work on files and build software. Choose a folder with
the **Project** button; file tools work only inside it.

| Step | Permission |
|---|---|
| Read, list and search files in the project folder | free |
| Create, edit, move files in the project folder | asked; you may allow all edits of one chat |
| Delete (to the Recycle Bin) | always asked |
| Run a command | always asked, with the exact command line |
| Search the web, open a page, download a file | always asked; you see the request and the results, and choose the folder |
| Use a program (compiler, build tool) | asked once; you can type where you have it (searched four folders deep) |

- **A command you allow can do anything your Windows account can**, also outside the project folder and online. Read it
  before you press Run. The app warns when a command looks like it reaches the internet, but it cannot recognise every one.
- Allowed programs are listed in `DATA\tools.csv`; delete a line to take the permission back.
- Web pages and files can contain text meant to mislead the model. The permission questions are your protection.
- Web search uses DuckDuckGo's plain page (`search_url` in the settings); the site may refuse automated requests.
- Web users and anonymous visitors only get chat, attachments and files the assistant saves for them to download.

**Artifacts** of the open chat are listed on the right; **This chat / All chats** switches to every file (also those
of deleted chats). On the PC a click shows the file in Explorer (nothing is run from the list); in a
browser it downloads it. The menu of a file (right click, long press or the dots) copies it to a folder or downloads
it, attaches it to your message, renames it (the chats that show it follow) or deletes it. Tick several files to copy or
download, attach or delete them together. On the PC deleted files go to the Recycle Bin, where the drive has one.

**Tasks.** Running and waiting tasks are listed above the artifacts and can be stopped from their menu. Finished ones
stay below them (done, failed or stopped, with the reason and the time) until you remove them or press **Clear**.

**Long chats.** When a chat fills about 80 % of the model's memory, older messages are summarised for the model (also by
the **Compress** button). You still see the whole chat. A summary loses detail, and writing it can take minutes.

## The browser panel
The **globe button** at the top right opens a browser inside the window, with tabs and an address bar. Ask for things
like "at example.org find all news about puppies" or "open the shop, search for a kettle and compare the prices".
The assistant can read pages, click, fill forms, press "close ad" buttons, change how a page looks, list the network
requests and send one again, and check that something is on a page.

**Scenarios.** Say "make it Scenario 1" after the assistant did something, or press **Record**, act on the page yourself
and press **Stop**. A scenario is a small `.scenario.json` file in the artifact list. Say "play Scenario 1", drag the
file onto the chat, or describe the steps in your own words.

**Permissions** (Settings > Allowed tools > Browser): by default each site is asked once per chat. Running code on a page
is asked, and sending a request again or clicking a button that buys, sends or deletes is asked every time. You type
passwords yourself. The panel has its own profile (`DATA\browser`), separate from your browsers. It is in the app's own
window only, not in the web chat. A web page can contain text that tries to steer the model: read what you allow.

**Lifting the questions.** Under Browser, three switches (off by default) let the assistant type passwords, buy and pay
without asking, and delete without asking. While any is on, the panel has a glowing red frame headed DANGER ZONE. With the
password switch on, scenarios and the chat history hold passwords as plain text. A web page can try to steer the model, and a
purchase or deletion may not be reversible. Sending and publishing are still asked.

## Pictures
**`/image your description`** sends your words to the picture generator exactly as written: the chat model is not used
and never sees the message. Options before the description: `--portrait`, `--landscape`, `--wide`, `--tall`,
`--square`, `--size 320x320`, `--seed N`. It makes new pictures from words only.

Ask for a picture in the chat, or attach one and ask for a change. Two generators:

- **Built in:** [stable-diffusion.cpp](https://github.com/leejet/stable-diffusion.cpp) with **SDXL Base 1.0** and its
  fixed VAE (download both on **Settings > Models**, or point to your own files on **Settings > Images**). Runs on CUDA,
  Vulkan (NVIDIA, AMD, Intel graphics) or the processor.
- **Dopplers Bakery** (optional, Krea 2): set the path of `DopplersBakery.exe`; it then makes the pictures by default.
  **Settings > Images** can choose the built-in one instead, ask once in each chat, or switch the built-in Stable
  Diffusion generator off. The button under a picture makes it again with the other generator or another model.
  Its own Krea settings (where it runs, model, LoRA, steps, guidance, sampler, schedule) are on the same page. With the
  built-in generator off, its settings, image LoRAs and downloads are hidden.

**Exact wishes.** A size ("320 by 320"), "negative prompt: ..." and "pre prompt: ..." are used as you write them, also
after `/image`. The picture is generated large and then cut and scaled to the exact size (16 to 4096 pixels). With Krea,
a negative prompt raises the guidance to 2, which takes about twice as long.

The chat model rewrites your description into a better prompt (can be switched off); sizes are limited to those SDXL was
trained on, with a standard list of things to avoid. When the card is too small for both, the chat model is unloaded while
the picture is made. Anonymous web visitors get one picture per visit (`anonymous_images`).

**LoRAs** (image generator only). Put files in `MODEL\LORAs` and switch them on in **Settings > LoRAs**: order and strength matter.
`.gguf` adapters go to the chat model, others to the image model. An LCM adapter switches to 8 fast steps by itself.

Measured on an RTX 3080 Ti, 1024 x 1024: CUDA 16 s (10 s with the LCM LoRA), Vulkan 25 s, Bakery about a minute.

### Logs for graphics problems
- `DATA\logs\strata.log`: the language model engine's own messages.
- `DATA\logs\images\*.log`: one per picture - adapters and drivers, devices the engine sees, its full output, and the
  graphics use of the engine every second.
- `DATA\logs\gpu.log`: the graphics use during every chat answer.

## Sound, speech, video and 3D
These come from two separate programs; give their paths on **Settings > Media tools**.

| Ask for | Program | Notes |
|---|---|---|
| Music, sound effects, single sounds (MP3) | [Dopplers Bakery](https://github.com/ErickDoppler/Dopplers-Bakery) | without a length: songs 90-320 s, one-shots 4-30 s, effects 1-10 s; at most 380 s |
| Speech (WAV) | Bakery | voice in the settings or named in the chat |
| Video with sound, from words or a picture (MP4) | Bakery | 320 x 192, 5 s unless you give a size or length; needs a 12 GB graphics card and a lot of memory (Bakery names 80 GB) |
| 3D model from a picture (GLB, STL, OBJ, ...) | [Doppler's 3D Curtain](https://github.com/ErickDoppler/Dopplers-3D-Curtain) (`d3c.exe`) | shape only; needs its shape model; about half an hour without an NVIDIA card (the app asks first) |
| 3D file: information, convert, reduce, wrap | 3D Curtain | on files made or attached in the chat |

A feature appears only when the program says its models are there (choose or download them in that program).
Logged-in web users get these tools; anonymous visitors do not. Results play in the chat and are listed as artifacts.

Measured on an RTX 3080 Ti, including unloading the chat model: sound effect, speech or 20 s of music well under a
minute; a 3D model about 1.5 minutes; the 5 s video about 2 minutes.

## Folders
```
DopplersLLMPlay.exe
DATA\     settings.csv, users.csv, PlayUsers.exe, engines (strata\, sd\), logs\
MODEL\    .gguf and .strata models, Qwen4\, SD\ (image models), LORAs\ (image adapters)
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
3. Run `build.bat`; the app is in `dist\`. `package.bat` makes the release zip in `release\`. Icons are drawn by
   `tools\makeicons.ps1`.
4. Checks of the assistant's tools: `build.bat --target agent_test`, then `build\agent_test.exe <empty folder>`.

## License
Free for **personal use**; **enterprise / organizational use requires a paid license of US$100 per workstation** that
launches the app. Source-available, not open source. See [LICENSE](LICENSE). STRATA (MIT), stable-diffusion.cpp (MIT), the WebView2 loader
(Microsoft's licence) and the models have their own terms.
