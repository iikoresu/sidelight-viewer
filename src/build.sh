#!/bin/sh
# Builds with MinGW-w64 on Linux, WSL or MSYS2.
set -e
cd "$(dirname "$0")"
x86_64-w64-mingw32-windres app.rc -O coff -o app.res
x86_64-w64-mingw32-g++ -std=c++17 -O2 -s -Wall -Wextra -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 \
    -municode -mwindows -static main.cpp app.res -o ../Sidelight.exe \
    -ld2d1 -ldwrite -lwindowscodecs -lole32 -luuid -lshell32 -ladvapi32
rm app.res
