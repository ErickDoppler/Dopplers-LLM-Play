@echo off
rem Voice Trainer window: built with the toolchain in c:\workenv
set PATH=c:\workenv\w64devkit\bin;%PATH%
cd /d %~dp0
windres app.rc -O coff -o "%TEMP%\voicetrainer.res" || exit /b 1
g++ -O2 -std=c++17 -municode -mwindows -static -s app.cpp "%TEMP%\voicetrainer.res" -lcomctl32 -lshell32 -lole32 -luuid -lgdi32 -o VoiceTrainer.exe || exit /b 1
del "%TEMP%\voicetrainer.res"
echo built trainer\VoiceTrainer.exe
