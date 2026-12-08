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
3. Settings opens by itself: download the engine and a model. NOTHING is downloaded until you press the button.
   Engine 65 MB, Inkling-2-Mini model 17.6 GB, picture input 346 MB. Optional: CUDA libraries for NVIDIA cards,
   the image engine and Stable Diffusion XL (about 7.4 GB).
   You can also point Settings > Models to a .gguf model you already have.
4. Closing the window keeps the app in the system tray. Right-click the tray icon to exit.
5. In the chat, "/image your description" sends your words straight to the picture generator.
6. Settings > Models also offers uncensored third-party builds of the model. The list at the top of the window
   switches models; Settings > Web access chooses the model for anonymous visitors.
7. NVIDIA cards (driver 580.65 or newer, about 64 GB of memory): Qwen4-35B-A3B, uncensored, in three sizes.
   Tick one in Settings > Models > Downloads; the engine it needs is ticked with it. 35 to 52 GB.

Updating: choose Exit in the tray menu, then copy the new folder over the old one. Models, chats and settings stay.

Needs
- Windows 10 (version 1803 or newer) or 11, 64-bit.
- 32 GB of memory for Inkling-2-Mini.
- Microsoft Visual C++ runtime:  https://aka.ms/vs/17/release/vc_redist.x64.exe
- Microsoft Edge WebView2 Runtime (present on most PCs).

Web access is off. Switch it on in Settings > Web access and add users in Settings > Users.

Folders:  DATA (settings, users, engines, logs)   MODEL (models, LoRAs)   OUTPUT (chats and files per user)

Full description: https://github.com/ErickDoppler/Dopplers-LLM-Play
License: free for personal use; enterprise use needs a paid license (see LICENSE.txt).
