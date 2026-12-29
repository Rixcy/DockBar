#!/bin/sh
# Run after ./build.sh with the same MinGW toolchain, on Windows. Pass an existing folder to keep PNG captures.
set -eu
cd "$(dirname "$0")/.."
CXX=${CROSS-x86_64-w64-mingw32-}g++
command -v "$CXX-posix" >/dev/null 2>&1 && CXX="$CXX-posix"
O=${OBJ-build}
"$CXX" -std=c++17 -O1 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000006 -D_USE_MATH_DEFINES -static \
    tests/tray.cpp $(ls "$O"/*.o | grep -v /main.o) -o "$O/tray-test.exe" -Wl,--wrap=_ZN7Surface7presentEP6HWND__ii \
    -lgdiplus -ldwmapi -lshcore -lwindowscodecs -liphlpapi -lpowrprof -lole32 -loleaut32 -luuid -lshlwapi -lshell32 -lversion -lgdi32 -luser32 -ladvapi32 -lwinhttp -lruntimeobject
"$O/tray-test.exe" "$@"
