#!/bin/bash
# Build the native app with the winlibs mingw-w64 (posix threads) toolchain,
# which runs under Wine because it is a Windows-hosted compiler.
set -euo pipefail
export WINEPREFIX="$HOME/.wine64st"
export WINEDEBUG=-all
WINE="$HOME/toolchain/wine/bin/wine"
GPP="$HOME/toolchain/mingw64/bin/x86_64-w64-mingw32-g++.exe"

cd "$(dirname "$0")"
OUT="${1:-/tmp/SmarterTubeNative.exe}"

# Wine needs Windows-style paths for the compiler's arguments.
winpath() { "$HOME/toolchain/wine/bin/winepath" -w "$1" 2>/dev/null; }

ARGS=()
for f in src/main.cpp src/ui.cpp src/data.cpp src/net.cpp src/json.cpp src/task.cpp src/util.cpp; do
  ARGS+=("$(winpath "$PWD/$f")")
done
OUTW="$(winpath "$OUT")"

time "$WINE" "$GPP" -std=c++17 -O2 -municode -mwindows -static \
  -Wall -Wextra -Wno-unused-parameter -Wno-unknown-pragmas \
  -o "$OUTW" "${ARGS[@]}" \
  -lgdiplus -lwinhttp -lcrypt32 -lole32 -luuid -lshell32 -luser32 -lgdi32 -lcomdlg32 -ladvapi32 -static-libgcc -static-libstdc++

ls -l "$OUT"
