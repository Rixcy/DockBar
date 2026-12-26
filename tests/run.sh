#!/bin/sh
# Checks the Mac keyboard shortcuts in the built DockBar.exe. Needs Wine, Xvfb and the MinGW-w64 compiler.
set -e
cd "$(dirname "$0")/.."
T=$(mktemp -d); X=
export WINEPREFIX="${TEST_PREFIX-$T/wine}" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="
WINE=${WINE-wine}; WINESERVER=${WINESERVER-wineserver}
trap '$WINESERVER -k 2>/dev/null || true; [ -z "$X" ] || kill $X 2>/dev/null || true; rm -rf "$T"' EXIT
${CROSS-x86_64-w64-mingw32-}g++ -std=c++17 -O1 -Wall -Wextra -static -o "$T/test.exe" tests/mackeys_test.cpp -luser32
export DISPLAY=:${TEST_DISPLAY-97} # a virtual screen, never the developer's own
Xvfb $DISPLAY -screen 0 1280x800x24 >/dev/null 2>&1 & X=$!
sleep 1
$WINE wineboot -i >/dev/null 2>&1
rc=0
$WINE reg delete 'HKCU\Software\DockBar' /f >/dev/null 2>&1 || true
for mode in off on; do # the first pass ends by turning them on; the second checks that a restart remembers
  echo "Shortcuts $mode"
  $WINE DockBar.exe --portable >/dev/null 2>&1 & D=$!
  sleep 5
  kill -0 $D 2>/dev/null || { echo "FAIL  DockBar is not running"; exit 1; }
  timeout 100 $WINE "$T/test.exe" $mode || rc=1
  $WINE DockBar.exe --portable --quit >/dev/null 2>&1 || true
  wait $D || true
done
exit $rc
