#!/bin/sh
# Run after ./build.sh. Usage: [RUNNER=wine] tests/dock.sh [capture.jpg]
set -eu
cd "$(dirname "$0")/.."
# Both fixtures include the real dock and icon renderer, replacing only the controller.
test=dock
exclude='main|dock|icons'
if [ "${1-}" = --badges ]; then test=badges; shift; else exclude="$exclude|previews"; fi
CXX=${CROSS-x86_64-w64-mingw32-}g++
command -v "$CXX-posix" >/dev/null 2>&1 && CXX="$CXX-posix"
O=${OBJ-build}
"$CXX" -std=c++17 -O2 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000006 -D_USE_MATH_DEFINES -static \
    "tests/$test.cpp" $(ls "$O"/*.o | grep -Ev "/($exclude)\.o$") -o "$O/$test-test.exe" \
    -lgdiplus -ldwmapi -lshcore -lwindowscodecs -liphlpapi -lpowrprof -lole32 -loleaut32 -luuid -lshlwapi -lshell32 -lversion -lgdi32 -luser32 -ladvapi32 -lwinhttp -lruntimeobject
${RUNNER-} "$O/$test-test.exe" "$@"
