@echo off
rem Dopplers LLM Play build: uses the toolchain in c:\workenv
set PATH=c:\workenv\w64devkit\bin;c:\workenv\ninja;c:\workenv\cmake-4.4.3-windows-x86_64\bin;%PATH%
cd /d %~dp0
if not exist third_party\webview2\build\native\include\WebView2.h (
  echo Missing third_party\webview2: unpack the Microsoft.Web.WebView2 NuGet package there ^(see README.md^).
  exit /b 1
)
if not exist build\CMakeCache.txt cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++ || exit /b 1
cmake --build build %* || exit /b 1
if not exist dist\DATA mkdir dist\DATA
if not exist dist\MODEL mkdir dist\MODEL
if not exist dist\OUTPUT mkdir dist\OUTPUT
copy /y build\DopplersLLMPlay.exe dist\ >nul || exit /b 1
if not exist dist\DATA\personas mkdir dist\DATA\personas
copy /y personas\*.txt dist\DATA\personas\ >nul || exit /b 1
copy /y build\PlayUsers.exe dist\DATA\ >nul || exit /b 1
copy /y third_party\webview2\build\native\x64\WebView2Loader.dll dist\DATA\ >nul
echo built dist\DopplersLLMPlay.exe
