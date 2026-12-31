@echo off
rem Builds ClaudeLiveView.exe with MinGW-w64 (g++ 13 or newer).
rem Uses the compiler in your PATH, or the one in C:\mingw64.
cd /d "%~dp0"
if exist C:\mingw64\bin\g++.exe set PATH=C:\mingw64\bin;%PATH%
if not exist obj mkdir obj
mingw32-make -j3 || exit /b 1
echo Built ClaudeLiveView.exe
