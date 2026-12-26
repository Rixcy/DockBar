#!/bin/sh
# Run after ./build.sh with the same MinGW toolchain, on Windows or under Wine.
set -eu
cd "$(dirname "$0")/.."
CXX=${CROSS-x86_64-w64-mingw32-}g++
command -v "$CXX-posix" >/dev/null 2>&1 && CXX="$CXX-posix"
O=${OBJ-build}
"$CXX" -std=c++17 -O2 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -static \
    tests/cursor.cpp "$O/util.o" -o "$O/cursor-test.exe" \
    -lgdiplus -ldwmapi -lshcore -lole32 -luuid -lshell32 -lgdi32 -luser32 -ladvapi32
${RUNNER-} "$O/cursor-test.exe"
