#!/bin/sh
# Builds DockBar.exe with the free MinGW-w64 compiler (Ubuntu: apt install g++-mingw-w64-x86-64-posix; Windows: MSYS2).
set -e
cd "$(dirname "$0")"
P=${CROSS-x86_64-w64-mingw32-}
CXX=${P}g++; command -v ${CXX}-posix >/dev/null 2>&1 && CXX=${CXX}-posix
O=${OBJ-build}; mkdir -p "$O"
# Use the same version for Settings, update checks and Windows file properties.
printf '%s\n' "${DOCKBAR_VERSION:-2.1}" | awk -F '[.]' '
  { sub(/^v/, "") }
  NR != 1 || NF < 2 || NF > 4 { exit 1 }
  { for (i = 1; i <= NF; i++) if ($i !~ /^(0|[1-9][0-9]*)$/ || $i > 65535) exit 1
    printf "#define DOCKBAR_VERSION \"%s\"\n#define DOCKBAR_VERSION_NUM %d,%d,%d,%d\n", $0, $1, $2, $3, $4 }
' > "$O/dockbar-version.h" || { echo "Expected a numeric DockBar version such as v2.3.1" >&2; exit 1; }
# A pipe starts cmd.exe on Windows, which loses the current directory on WSL shares.
${P}windres --use-temp-file -I "$O" --include-dir src src/app.rc -O coff -o "$O/app.o"
finish() { for p in $pids; do wait $p; done; pids=; }
i=0
for f in src/*.cpp; do # one per processor at a time: all of them together need about 7 GB of memory
  $CXX -std=c++17 -O2 -I "$O" -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000006 -D_USE_MATH_DEFINES \
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-cast-function-type -c "$f" -o "$O/$(basename "$f" .cpp).o" & pids="$pids $!"
  i=$((i + 1)); [ $((i % $(nproc))) -ne 0 ] || finish
done
finish
$CXX -municode -mwindows -static -s -o DockBar.exe "$O"/*.o \
  -lgdiplus -ldwmapi -lshcore -lwindowscodecs -liphlpapi -lpowrprof -lole32 -loleaut32 -luuid -lshlwapi -lshell32 -lversion -lgdi32 -luser32 -ladvapi32 -lwinhttp -lruntimeobject
# shlwapi comes before shell32: MinGW's shell32 also claims SHLockShared and friends, and Windows then refuses to start the program.
ls -l DockBar.exe
