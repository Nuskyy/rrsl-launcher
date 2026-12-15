#!/usr/bin/env bash
# Compile « RRSL Launcher.exe » (Windows x64) depuis Linux ou macOS avec Zig.
#   pip install ziglang==0.17.1
#   ./build.sh 1.2.0        -> dist/RRSL Launcher.exe en version 1.2.0
set -euo pipefail

VERSION="${1:-1.1.0}"
VERSION="${VERSION#v}"
if ! [[ "$VERSION" =~ ^[0-9]+(\.[0-9]+){0,3}$ ]]; then
  echo "Version invalide : $VERSION (attendu : 1.2.0)" >&2
  exit 1
fi
IFS=. read -r V1 V2 V3 V4 <<< "$VERSION"
VERSION_COMMA="${V1:-0},${V2:-0},${V3:-0},${V4:-0}"

cd "$(dirname "$0")"
sed -e "s/@VERSION_COMMA@/$VERSION_COMMA/g" -e "s/@VERSION@/$VERSION/g" src/app.rc.in > src/app.gen.rc
mkdir -p dist

python3 -m ziglang cc -target x86_64-windows-gnu -O2 -Wall -Wextra -Wl,--subsystem,windows -s \
  "-DAPP_VERSION=L\"$VERSION\"" \
  src/main.c src/app.gen.rc -o "dist/RRSL Launcher.exe" \
  -lcomctl32 -lshlwapi -luxtheme -ladvapi32 -lgdi32 -luser32 -lurlmon -lwininet \
  -lwintrust -lole32 -lshell32 -lmsimg32 -ldwmapi -lgdiplus

echo "OK : dist/RRSL Launcher.exe (version $VERSION)"
