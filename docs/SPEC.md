# Dopplers LLM Play - specification

A native Windows app (C++) that runs a local language model on any Windows PC, with a chat in a WebView2 window
and in the browser, an agent that edits files and builds software with permission, and Dopplers Bakery and
Doppler's 3D Curtain as external tools. This file records the owner's requirements and decisions.

## Engine
* llama.cpp (official release `llama-server`, run as a child process; Inkling support needs b12828 or newer; pinned: **b12844**).
* Main model: **Inkling-2-Mini** (ggml-org GGUF `IQ4_NL`, 17.6 GB) with image input (`mmproj` file).
* Universal: any `.gguf` chat model in `MODEL\` can be selected.
* Backends: CUDA (optional download), Vulkan (NVIDIA / AMD / Intel, integrated included), CPU.
* Weakest supported laptop: 4 cores at 4 GHz, 32 GB RAM.
* The app checks and proposes to download models and CUDA libraries (as Dopplers Bakery does).

## Context
* Long context; size chosen dynamically from available RAM (adjustable).
* Compression of a chat: a button, and automatic near the limit. Older turns become a summary, the full history stays on disk.

## Folders (distribution)
```
Dopplers-LLM-Play\
  DATA\      libraries, settings, users, utilities
  MODEL\     models
  OUTPUT\    artifacts and chat sessions, per user
    default\     the Windows session user
    anonymous\   anonymous web sessions
    <user>\      configured users
```

## Agent safety ("plan freely, then allow each step")
* Desktop user: full access inside a chosen project folder.
* Nothing is downloaded and nothing on the web is accessed without direct permission.
  1. "For your task I need to perform this edit / operation and I need tool N. May I look for it online?"
  2. After searching: "May I download it?"
  3. The user gives the folder to store the tool; it is downloaded.
  4. "May I use it?"
  5. If the user says they have the tool, the agent asks for a path and may search up to four subfolders deep.
* Builds: same rules for compilers and build tools.
* Web search: the agent proposes it; the user permits it and sees the search request and the results.
* Web users: may upload files for analysis and get replies and artifacts in the chat. They cannot edit anything
  on the PC. They may use the media tools. Anonymous visitors: chat and file analysis only; anonymous access can be switched off.

## Users and web
* One web server, configurable for use from anywhere. Built-in HTTPS (Windows TLS; self-signed or own certificate).
* Users in one CSV, settings in another. Passwords stored as MD5 hashes; the browser never sends a plain password:
  challenge login, the reply is `MD5(code + MD5(password))`. Lockout after repeated failures.
* A small utility exe in `DATA\` adds and edits users and sets passwords.
* Desktop: opens in the `default` chat (no password); a Login button switches to a configured user.
* Web: opens a blank anonymous chat (not saved, dropped on reload, no left menu); Login gives the user's own chats.
* Up to three answers are in progress at the same time and take turns on the model, one request each (`src/core/turns.h`):
  the answer with the fewest requests so far goes first. Each chat's tools keep to their own browser tab. Qwen4 runs with
  `--parallel 2` (setting `strata_slots`): the app sends a prompt to the slot that has read its start (`GEN` for slot 0,
  `BGEN 1` for the second), else to slot 0, or to the longest unused slot while another answer is under way.



## Interface (one HTML interface, WebView2 on the desktop)
* Left: New Chat and previous chats; rename, move, group, fork, delete from the context menu; adjustable width.
* Middle: the chat.
* Right: running tasks; below them the generated artifacts.
  * Desktop click: show the file in Explorer. **Never run artifacts from this list.**
  * Web click: normal browser download (the browser renames duplicates).
* Web / small screens: left and right menus collapse; swipe to open and close; long press opens an item's menu.
* Taskbar button while the window is open; minimised or closed, the app lives in the system tray only; Exit in the tray menu.
* Good application icons.

## External tools
* Settings menu with the tool locations: Dopplers Bakery and Doppler's 3D Curtain.
* Images from text and image editing (Bakery's principles and limits), 3D models from images, music and sound effects,
  video from text and from images.
* The language model may be unloaded while a tool runs, then reloaded.
* The tools may be changed when needed; commit, push and release them once the changes are final.
* Known limits to tell the user: Bakery video needs a 12 GB GPU; image-to-3D without CUDA is very slow.

## Project
* `DopplersLLMPlay.exe`, GitHub repository like Dopplers Bakery's (public, same licence).

## Milestones
1. Model and CUDA download; chat on CUDA, Vulkan and CPU.
2. Users, web access (HTTPS, login), chat management, swipe menus.
3. File editing, build and download agent with permissions; context compression.
4. Media tools (Bakery, Curtain) and artifacts.
5. System tray, icons, polish, release.

## Progress
* Milestone 1 done (2026-11-29).
* Milestone 2 done (2026-11-29). Notes: the certificate is made with the classic Windows provider and signed by the app,
  because some PCs disable the "CNG Key Isolation" service. "Move" of a chat means moving it between groups; chats are
  ordered by last use.
* Milestone 3 done (2026-11-29): agent tools with permissions, artifacts list (pulled forward from milestone 4),
  context compression. Left for milestone 4: Bakery and 3D Curtain tools and their settings.

## Added requirements (2026-11-29), before milestone 4
* Day / night mode (done).
* Settings menu in the app's own window only: models, users, LoRAs and the other important settings (done except LoRAs,
  which come with the image generator). Model paths editable, with a Test button (done).
* CUDA speed (investigated and improved: expert placement, llama.cpp --no-op-offload).
* Images inside the app: SDXL on CUDA, Vulkan, CPU and Intel integrated graphics; model download or manual path;
  better and more stable prompts; choice between Bakery (Krea) and the internal generator when Bakery is set up;
  a LoRA list for MODEL\LORAs with enable / disable, refresh and priority, applied as a chain.
  Reference: https://github.com/intel/openvino-ai-plugins-gimp ("complete port of OpenVINO in C++" - open questions).
* Images (2026-11-29): done with stable-diffusion.cpp. Decisions: OpenVINO skipped for now, Vulkan on Intel graphics with
  logging; SDXL Base 1.0 + fixed VAE downloadable or manual path; LoRAs for image and chat model; improved prompts; the
  generator is asked on the first picture of a chat, with a button under each picture to use another one; anonymous
  visitors one picture per visit (setting). Not verified on an Intel laptop.
* Milestone 4 done (2026-11-30): music, sound effects, speech and video through Bakery's command line; 3D from pictures
  and 3D file work through d3c. Neither program needed changes. Left: milestone 5 (tray, icons, release).
* Milestone 5 done (2026-11-30): tray behaviour, own icons, version information, package script, release 0.5.0.
  Open: testing on an Intel / AMD laptop; code signing.

## Release 0.5.1 (2026-11-30)
* `/image description`: a picture straight from the generator, without the chat model (text to picture only).
* Finished tasks are listed and can be removed one by one or all at once; running ones can be stopped from the list.
* Artifacts: menu for each file (show or download, copy, attach, rename, delete) and group actions with checkboxes.
* The chat goes to the end when something new arrives, also while pictures are still loading.

## Release 0.5.2 (2026-11-30)
* Artifacts are listed per chat session (recorded in the chat file); a switch lists those of all chats.
* Downloads for three uncensored third-party builds of Inkling-2-Mini (fixed revisions, checksums, picture input), marked as such.
* A model list at the top of the window switches models; anonymous visitors have their own model setting (default: the
  standard model). One engine: it reloads between the two, users before visitors.
* Fixed: the chat no longer jumps back to an earlier picture; messages on screen are kept when it updates.
* Fixed: stopping a Bakery job (or closing the app during it) no longer leaves Bakery in its processor-only safe mode.

## Release 0.5.3 (2026-11-30)
* Bakery (Krea 2) is the default picture generator (older settings on "ask" move to it once); the built-in Stable Diffusion
  generator can be switched off.

## Release 0.5.4 (2026-11-30)
* Fixed: in a browser, saving a file no longer depends on the browser's separate download, which can refuse a
  self-signed certificate.
* Krea settings on the Images page; with the built-in generator off its settings, image LoRAs and downloads are hidden.
* Exact picture size, negative prompt and pre-prompt, taken from the user's words or passed by the chat model.
* The phone layout (sliding side panels) is also used on small touch screens up to 1100 px, such as a phone held sideways.
* Fixed on phones: long file names and messages no longer make the page wider than the screen.
* Phones: the app is exactly the size of the visible page, fields use 16 px text so the browser does not zoom on focus,
  and "#size" after the address shows what the phone reports.

## Release 0.5.5 (2026-11-30)
* Fixed: on phones the dimming layer lay over the side panels (since 0.5.4), so nothing in them could be tapped.
* "+ New chat" always makes a new chat; the menu dots are visible on touch screens.

## Release 0.6.0 (2026-12-08)
* Second runner: STRATA's engine for Qwen4-35B-A3B `.strata` packs, chosen by the model file (see QWEN4-STRATA.md).
  llama.cpp stays for every `.gguf`.
* The engine, shared files and the three pack sizes are in Settings > Models > Downloads; a pack brings what it needs.
* Not done: monitor page, context ring in the new form, OpenAI/Anthropic-compatible API, other STRATA model families.

## STRATA only (0.7.0, 2026-12-08)
Replaces the first decisions above about llama.cpp, backends and "any .gguf".
* llama.cpp is gone. STRATA's `strata-inkling` runs Inkling-2-Mini (`.gguf` and `.strata`), `strata-q4-lite` runs Qwen4.
  The prompt and reply formats are in `inkling.cpp` and `qwen4.cpp`; Inkling's prompts were checked token for token
  against llama.cpp b12844 before it was removed (only difference: control tokens typed into a message stay plain text).
* NVIDIA only (STRATA also has AMD and Intel Arc builds: not wired up, not tested).
* One answer at a time. No chat-model LoRAs. Picture input needs STRATA's `.strata` vision file, not `mmproj`.

## First run (2026-12-08)
* On the first start a dialog asks to download everything, with a tab per card: 3060 (Qwen4 Compact), 4080 (Compact and
  Balanced), 5090 (all three). Every tab has the engines, Inkling-2-Mini with picture input and the image generator.
* The tab matching the found card is selected. Under 60 GB of memory Qwen4 is not ticked. Uncensored Inkling builds
  and the CPU/Vulkan image engine are never ticked.

## Exit and restart (2026-12-08)
* Exit takes as long as unloading the model, with the window already gone, so a copy started meanwhile used to be told
  that the app is "already running". Now the closing copy puts up a named mark and the new one waits for it.
* A closing copy that has not finished after 40 s ends itself (its engines end with it). The model is unloaded early,
  and `DATA\logs\app.log` gets one `exit:` line per step.

## The model while Bakery or the image generator works (2026-12-09)
* Tried and rejected: leaving the loaded model on the card (Windows does not move its graphics memory away: a Bakery
  picture took 438 s instead of 46 s), and NVIDIA's checkpoint calls that copy a process's graphics memory to RAM
  (`cuCheckpointProcess*`: the driver answers "not supported" on Windows). STRATA has no command for it either, so the
  model leaves the card completely for the time of the job, as before.
* With 64 GB of RAM or more (`Engine::plentyOfRam`, total memory of at least 60 GiB) the cost of coming back is small:
  the Qwen4 lookup table (20 GB) is not locked into memory (`--ple-io mmap`) but left to the file cache, and a
  background read keeps the file cached (also before the first load). Loading takes about 9 s instead of 50 s, unloading
  4 s instead of 12 s, decoding speed is the same.
* When the job ends, a model that was loaded is loaded again at once (`Engine::giveBack`), so the next message need not
  wait. A job that asks for the card while it loads ends that load at once. Unload during a job stays unloaded.
* Measured on the 12 GB RTX 3080 Ti with Qwen4 Balanced: a Bakery picture 32 s beside nothing, reload 9 s, prompt of
  2.7 K tokens 2.4 s once the file is cached; with the file cold, that prompt takes about 50 s from a hard drive.
* Programs the app starts get only their three standard handles (`sys::startProcess`): before, a file written at that
  moment could be inherited by the engine and block saving that chat until the engine ended (error 32).

## Browser actions (2026-12-12)
- A second WebView2 (own profile `DATA\browser`) lies over the panel of the chat page; not an iframe: many sites refuse to
  be framed and a frame cannot be scripted. `src/ui/browser.*` drives it through the DevTools protocol (evaluate, input,
  network log, recorder binding); `src/core/webact.*` holds the model's `browser_*` tools, permissions and scenarios.
- The chat's view must stay at the bottom of the child windows, else the pages are hidden behind it.
- Only http and https pages; never the app's own address. Downloads the assistant's clicks would start are cancelled.
- Scenario: `{"llmplayScenario":1,"name","goal","steps":[{"do":"open|click|type|select|press|scroll|wait|check|js|goal",...}]}`.
  Passwords are never stored. A failed step goes back to the model, which can go on with `from=`.
- Verified on a local test page with Qwen4 Balanced: find text, close all ads, click, network log, resend POST, restyle,
  save, play, record with real mouse and key messages, play an attached file. Not tried on public sites.
- Settings `browser_passwords`, `browser_purchases`, `browser_deletes` (default off, changed from the app window only, each confirmed)
  lift the password rule and the buy and delete questions; any of them on draws the red DANGER ZONE frame.
- Test reports and schedules (`src/core/schedule.*`, `DATA\schedules.json`, setting `browser_schedules`, default off) replay
  without the model: own tab, only approved sites, every question answered "deny", danger switches ignored, the scenario
  file pinned by a hash. A hidden page is drawn in a window off the screen for its picture, else none can be taken.
- Voice input (`src/core/voice.*`, `/api/voice`): the page records, resamples to 16 kHz mono WAV and posts it; whisper-cli
  (CPU, `DATA\whisper`, model in `MODEL\whisper`) makes the text, which goes into the message box and is never sent by itself.
- Documents (`src/core/docs.*`, tool `search_documents`): text, Office, PDF and FB2 files of the project folder, cut into
  passages and ranked by BM25 over words; `read_file` reads them as text, `show_document` and `/api/document` put the text in
  the reading panel, and attached documents go to the model as text. PDF (`src/core/pdf.*`), DOC, RTF and FB2
  (`src/core/books.*`) are read by our own code; `pdf_test` (cmake target) prints what is read from a PDF.
- Characters (`src/core/characters.*`, `DATA\personas\*.txt`, settings `character`, `child_age`; `/api/characters`): character
  and audience text is added to the instructions, safety rules are compiled in. `restrictions: none` in a
  definition (the Everyday file) drops the rules and the check; children's characters ignore it. Otherwise, before each answer
  a one-word check labels the
  message (crime, violence, self, trouble, danger) and a firm note goes with it. Children: no tools, no `/image`, answer hidden
  until a second check says SAFE (one rewrite, then a fixed reply). Both checks use the other engine slot.
- Hands-free (page script): an energy detector cuts speech, `/api/voice?live=1` reads it (short audio context, greedy,
  the name as hint, setting `speech_lang`, default auto; a resident local whisper-server while hands-free
  is on, clips up to 10 s); a 150 Hz high-pass and a settable gate; follow-ups far quieter than the calling voice are dropped; no partials while
  answering; spoken messages carry a stored app note (`appnote`, like the stopped and restarted ones, so the engine's
  prefix stays the same); deaf while anything of its own is sounding (and 0.9 s after), and words
  that repeat what was just read aloud are dropped; a voice scope (canvas) shows the microphone's level and state, the name opens a window in which no name is needed (`hf:window`, renewed
  by each turn), commands stop/goodbye/new chat/repeat, answers spoken with local Windows voices; names in `char_names`.
- 18+ (`adult`, default off): a line in the instructions either way (not for children's characters); forced off by a
  children's character; untrusted users never; with it on the pre-answer check also labels UNDERAGE, answered without the model.
- First answer of a chat in a run (`answered_`): `contextFrom` is set to the new message (`fresh`, `unfinished` on it) so
  earlier messages are not sent, unless the words ask to resume (`asksToResume`), which also restores them later.
- Chat search (`/api/find`): all words in one message, else anywhere in the chat.
- Local API (`src/web/openai.*`, setting `api`, off): `/v1` on the app's loopback listener only, bearer key from Settings.
