#!/bin/sh
# Checks the Mac title bars in the built DockBar.exe. Run after ./build.sh, on Windows with DockBar closed, or under Wine (RUNNER=wine).
set -eu
cd "$(dirname "$0")/.."
CXX=${CROSS-x86_64-w64-mingw32-}g++
command -v "$CXX-posix" >/dev/null 2>&1 && CXX="$CXX-posix"
O=${OBJ-build}
"$CXX" -std=c++17 -O1 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -Wall -Wextra -static tests/titlebars.cpp -o "$O/titlebars-test.exe" -luser32 -lgdi32
rc=0
was=$(${RUNNER-} reg query 'HKCU\Software\DockBar' /v TitleBars 2>/dev/null | grep -c 0x1 || true)
set_to() { MSYS2_ARG_CONV_EXCL='*' ${RUNNER-} reg add 'HKCU\Software\DockBar' /v TitleBars /t REG_DWORD /d "$1" /f >/dev/null; }
# Without this, Wine leaves title bars to the Linux window manager and there is nothing to cover or drag.
[ -z "${RUNNER-}" ] || $RUNNER reg add 'HKCU\Software\Wine\X11 Driver' /v Managed /d N /f >/dev/null
for on in 1 0; do
  set_to $on
  ${RUNNER-} ./DockBar.exe --portable & D=$!
  if [ $on = 1 ]; then ${RUNNER-} "$O/titlebars-test.exe" "$@" || rc=1; else ${RUNNER-} "$O/titlebars-test.exe" off || rc=1; fi
  ${RUNNER-} ./DockBar.exe --portable --quit
  wait $D || true
done
set_to "$was"
exit $rc
