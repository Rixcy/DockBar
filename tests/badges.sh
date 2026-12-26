#!/bin/sh
# Run after ./build.sh. Under Wine use RUNNER=wine tests/badges.sh --messages. Pass a folder to save the dock.
set -eu
cd "$(dirname "$0")/.."
CXX=${CROSS-x86_64-w64-mingw32-}g++
command -v "$CXX-posix" >/dev/null 2>&1 && CXX="$CXX-posix"
O=${OBJ-build}
"$CXX" -std=c++17 -O2 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000006 -D_USE_MATH_DEFINES -static \
    tests/badges.cpp $(ls "$O"/*.o | grep -Ev '/(main|dock|icons)\.o$') -o "$O/badges-test.exe" \
    -lgdiplus -ldwmapi -lshcore -lwindowscodecs -liphlpapi -lpowrprof -lole32 -loleaut32 -luuid -lshlwapi -lshell32 -lversion -lgdi32 -luser32 -ladvapi32
${RUNNER-} "$O/badges-test.exe" "$@"
