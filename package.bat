@echo off
rem Builds the app and puts a clean copy (no models, engines, chats or settings) into release\ as a zip file.
cd /d %~dp0
call "%~dp0build.bat" || exit /b 1
for /f "tokens=3" %%v in ('findstr /c:"#define PLAY_VERSION " src\version.h') do set VER=%%~v
if "%VER%"=="" (echo cannot read the version from src\version.h & exit /b 1)
set OUT=release\Dopplers-LLM-Play
if exist release\Dopplers-LLM-Play rmdir /s /q release\Dopplers-LLM-Play
mkdir %OUT%\DATA %OUT%\MODEL\SD %OUT%\MODEL\LORAs %OUT%\OUTPUT || exit /b 1
copy /y build\DopplersLLMPlay.exe %OUT%\ >nul || exit /b 1
copy /y build\PlayUsers.exe %OUT%\DATA\ >nul || exit /b 1
mkdir %OUT%\DATA\personas || exit /b 1
copy /y personas\*.txt %OUT%\DATA\personas\ >nul || exit /b 1
copy /y third_party\webview2\build\native\x64\WebView2Loader.dll %OUT%\DATA\ >nul || exit /b 1
copy /y README-DIST.txt %OUT%\README.txt >nul || exit /b 1
copy /y LICENSE %OUT%\LICENSE.txt >nul || exit /b 1
copy /y third_party\webview2\LICENSE.txt %OUT%\LICENSE-WebView2.txt >nul || exit /b 1
rem Microsoft's Visual C++ runtime for the picture engine, so a fresh Windows needs no installer
copy /y LICENSE-VC-runtime.txt %OUT%\ >nul || exit /b 1
mkdir %OUT%\DATA\vc || exit /b 1
for %%f in (msvcp140 msvcp140_codecvt_ids vcruntime140 vcruntime140_1 vcomp140) do (
    copy /y %SystemRoot%\System32\%%f.dll %OUT%\DATA\vc\ >nul || exit /b 1
)
rem The voice pieces small enough to ship: speech recogniser, speech detector, the Ukrainian and the English voice. They are not kept
rem in git: this takes the copies the app itself downloaded into dist\ (Settings > Models > Downloads).
for %%f in (DATA\whisper\whisper-cli.exe MODEL\vad\silero_vad.onnx MODEL\liltts\model.onnx MODEL\liltts\ort.wasm.min.js MODEL\liltts-en\model.onnx) do (
    if not exist dist\%%f (echo dist\%%f is missing: download the voice packs in the app first & exit /b 1)
)
mkdir %OUT%\DATA\whisper %OUT%\MODEL\vad %OUT%\MODEL\liltts || exit /b 1
for %%f in (whisper-cli.exe whisper-server.exe whisper.dll) do copy /y dist\DATA\whisper\%%f %OUT%\DATA\whisper\ >nul || exit /b 1
copy /y dist\DATA\whisper\ggml*.dll %OUT%\DATA\whisper\ >nul || exit /b 1
copy /y dist\MODEL\vad\silero_vad.onnx %OUT%\MODEL\vad\ >nul || exit /b 1
for %%f in (ort.wasm.min.js ort-wasm-simd-threaded.mjs ort-wasm-simd-threaded.wasm uk-frontend.js model.onnx stress.bin.gz) do (
    copy /y dist\MODEL\liltts\%%f %OUT%\MODEL\liltts\ >nul || exit /b 1
)
mkdir %OUT%\MODEL\liltts-en || exit /b 1
for %%f in (model.onnx voice.json cmudict.dict.gz NOTICE.txt) do (
    copy /y dist\MODEL\liltts-en\%%f %OUT%\MODEL\liltts-en\ >nul || exit /b 1
)
copy /y LICENSE-third-party.txt %OUT%\ >nul || exit /b 1
set ZIP=release\DopplersLLMPlay-%VER%-win64.zip
if exist %ZIP% del /q %ZIP%
%SystemRoot%\System32\tar.exe -a -c -f %ZIP% -C release Dopplers-LLM-Play || exit /b 1
echo packaged %ZIP%
