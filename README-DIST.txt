Dopplers LLM Play
=================

!!! DISCLAIMER - READ BEFORE USE !!!
Neither the creator of this app nor any organization or person whose code, models, tools or services it uses, or
that helped to make it, bears any responsibility, legal or moral, for any damage arising from the use of this app
or its components, to the maximum extent permitted by law. The app has no content safety mechanisms of its own: it
is only a wrapper around what the models can do, and some models it offers have had their refusals removed.
USE IT AT YOUR OWN RISK.
  ! Mind your prompts, to avoid causing damage.
  ! Never use this app against other people or organizations.
  ! Check what the models produce, and read every command before you allow it.
  ! The end user alone is responsible for any damage, and for everything created with this app.
Full text and sources: https://github.com/ErickDoppler/Dopplers-LLM-Play


1. Unpack this folder anywhere you can write to (not into Program Files) and keep it together.
2. Run DopplersLLMPlay.exe. Windows may warn about an unknown publisher: the program is not signed.
3. The app asks you to download everything: choose your graphics card and press the button. NOTHING is downloaded
   before that.
     3060 (12 GB or less): about 58 GB - Inkling-2-Mini, Qwen4 Compact, image generator.
     4080 (16 GB):         about 79 GB - the same and Qwen4 Balanced.
     5090 (24 GB or more): about 105 GB - the same and Qwen4 Ultra.
   You can untick parts, or press "Not now" and choose later in Settings > Models.

4. Closing the window keeps the app in the system tray. Right-click the tray icon to exit.
   The globe button opens a browser inside the window: the assistant can read pages, click, fill forms, look at
   network requests and record or replay scenarios. It asks first (Settings > Allowed tools > Browser).
   The microphone button (or Ctrl+M) writes what you say into the message box; its speech model is
   part of the first-start download (Settings > Models). It needs a processor with AVX2.
   Search chats (above the chat list) finds an old answer. Set a chat's Project button to a folder to ask about the
   documents and books in it (PDF, DOC, DOCX, FB2 and more); the Read button shows their text beside the chat.
   Settings > Characters chooses who answers, children's characters included.
   A speech detector keeps barking and other noise from counting as speech, in hands-free talk and with the microphone
   button. A recording made with the button ends when you stop talking and is sent, if the message box was empty.
   In hands-free talk, Ukrainian answers are spoken with emotions, and English ones by the app's own voices: four
   women and two men. Both come with the first-start download. A Windows voice can be chosen instead under Settings > Characters,
   where each character's speed and pitch are set too, and words can be given a pronunciation.
   The headphones button is hands-free talk: say the character's name (Nova by default), then speak.
   Settings > Local API lets other programs on this PC use the model (OpenAI-compatible).
5. In the chat, "/image your description" sends your words straight to the picture generator.
6. Settings > Models also offers uncensored third-party builds of the model. The list at the top of the window
   switches models; Settings > Web access chooses the model for anonymous visitors.
7. NVIDIA cards (driver 580.65 or newer, about 64 GB of memory): Qwen4-35B-A3B, uncensored, in three sizes.
   Tick one in Settings > Models > Downloads; Core files (its engine) is ticked with it. 35 to 52 GB.

Updating: choose Exit in the tray menu, then copy the new folder over the old one. Models, chats and settings stay.

Needs
- Windows 10 (version 1803 or newer) or 11, 64-bit.
- An NVIDIA RTX graphics card with a current driver. Without one the language models do not run (use release 0.6.0).
- 32 GB of memory for Inkling-2-Mini, about 64 GB for Qwen4.
- Microsoft Edge WebView2 Runtime (present on most PCs).

Web access is off. Switch it on in Settings > Web access and add users in Settings > Users.

Folders:  DATA (settings, users, engines, logs)   MODEL (models, LoRAs)   OUTPUT (chats and files per user)

Full description: https://github.com/ErickDoppler/Dopplers-LLM-Play
License: free for personal use; enterprise use needs a paid license (see LICENSE.txt).
