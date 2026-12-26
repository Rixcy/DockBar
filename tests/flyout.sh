#!/bin/sh
# Run after ./build.sh with the same MinGW toolchain, on Windows 11 only: it opens the real panels for a few seconds.
set -eu
cd "$(dirname "$0")/.."
CXX=${CROSS-x86_64-w64-mingw32-}g++
command -v "$CXX-posix" >/dev/null 2>&1 && CXX="$CXX-posix"
O=${OBJ-build}
"$CXX" -std=c++17 -O2 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000006 -static \
    tests/flyout.cpp "$O/util.o" "$O/apps.o" -o "$O/flyout-test.exe" \
    -lgdiplus -ldwmapi -lshcore -lole32 -loleaut32 -luuid -lshell32 -lversion -lgdi32 -luser32 -ladvapi32
${RUNNER-} "$O/flyout-test.exe"
