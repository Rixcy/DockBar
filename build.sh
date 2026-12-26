#!/bin/sh
# Builds DockBar.exe with the free MinGW-w64 compiler (Ubuntu: apt install g++-mingw-w64-x86-64-posix; Windows: MSYS2).
set -e
cd "$(dirname "$0")"
P=${CROSS-x86_64-w64-mingw32-}
CXX=${P}g++; command -v ${CXX}-posix >/dev/null 2>&1 && CXX=${CXX}-posix
O=${OBJ-build}; mkdir -p "$O"
(cd src && ${P}windres app.rc -O coff -o "$OLDPWD/$O/app.o" 2>/dev/null) || ${P}windres -I src --include-dir src src/app.rc -O coff -o "$O/app.o"
for f in src/*.cpp; do
  $CXX -std=c++17 -O2 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000006 -D_USE_MATH_DEFINES \
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-cast-function-type -c "$f" -o "$O/$(basename "$f" .cpp).o" & pids="$pids $!"
done
for p in $pids; do wait $p; done
$CXX -municode -mwindows -static -s -o DockBar.exe "$O"/*.o \
  -lgdiplus -ldwmapi -lshcore -lwindowscodecs -liphlpapi -lpowrprof -lole32 -loleaut32 -luuid -lshlwapi -lshell32 -lversion -lgdi32 -luser32 -ladvapi32
# shlwapi comes before shell32: MinGW's shell32 also claims SHLockShared and friends, and Windows then refuses to start the program.
ls -l DockBar.exe
