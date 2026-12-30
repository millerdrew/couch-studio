#!/usr/bin/env bash
# Usage: ./build.sh [phase]     Result: dist/<content id>.pkg
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"; cd "$ROOT"
PHASE="${1:-0}"; LIBS=""; VERSION=01.00
case "$PHASE" in
  0) TITLE="Couch Recorder - Phase 0"; TITLE_ID=CRCD00000; LABEL=COUCHRECPHASE000 ;;
  1) TITLE="Couch Recorder - Phase 1"; TITLE_ID=CRCD00001; LABEL=COUCHRECPHASE001 ;;
  2) TITLE="Couch Recorder - Phase 2"; TITLE_ID=CRCD00002; LABEL=COUCHRECPHASE002; LIBS="-lSceAudioOut"; VERSION=01.01 ;;
  3) TITLE="Couch Recorder - Phase 3"; TITLE_ID=CRCD00003; LABEL=COUCHRECPHASE003; LIBS="-lSceAudioOut" ;;
  4) TITLE="Couch Recorder"; TITLE_ID=CRCD00004; LABEL=COUCHRECPHASE004; LIBS="-lSceAudioOut"; VERSION=01.03 ;;
  5) TITLE="Couch Studio"; TITLE_ID=CRCD00005; LABEL=COUCHSTUDIO00001; LIBS="-lSceAudioOut"; VERSION=01.04 ;;
  *) echo "Phase $PHASE does not exist yet" >&2; exit 1 ;;
esac
CONTENT_ID="IV0000-${TITLE_ID}_00-${LABEL}"
./tools/setup.sh
R="$ROOT/.tools/root/usr/lib"
export OO_PS4_TOOLCHAIN="$ROOT/.tools/openorbis/OpenOrbis/PS4Toolchain"
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1   # PkgTool otherwise needs libicu
T="$OO_PS4_TOOLCHAIN"
if [ "$(uname -s)" = Darwin ]; then
  BIN="$T/bin/macos"; FSELF="$BIN/create-fself-macos"
  llvm() { local t=$1; shift; case $t in ld.lld) /opt/homebrew/opt/lld/bin/ld.lld "$@" ;; *) "/opt/homebrew/opt/llvm/bin/$t" "$@" ;; esac; }
  pkgtool() { "$BIN/PkgTool.Core" "$@"; }
  nm() { llvm llvm-nm "$@"; }
  sha256sum() { shasum -a 256 "$@"; }
else
  BIN="$T/bin/linux"; FSELF="$BIN/create-fself"
  llvm() { local t=$1; shift; LD_LIBRARY_PATH="$R/x86_64-linux-gnu:$R/llvm-18/lib" "$R/llvm-18/bin/$t" "$@"; }
  pkgtool() { LD_LIBRARY_PATH="$ROOT/.tools/ssl11/usr/lib/x86_64-linux-gnu" "$BIN/PkgTool.Core" "$@"; }
fi

B="$ROOT/build/phase$PHASE"; P="$B/pkg"
rm -rf "$B"; mkdir -p "$P/sce_sys/about" "$P/sce_module" "$P/assets/fonts" dist
OBJS=()
SRC=(src/common/*.cpp "src/phase$PHASE"/*.cpp); [ "$PHASE" -lt 3 ] || SRC+=(src/dsp/*.cpp)
[ "$PHASE" -lt 4 ] || SRC+=(src/recorder/*.cpp)
for f in "${SRC[@]}"; do
  o="$B/$(basename "$f" .cpp).o"; OBJS+=("$o")
  llvm clang++ --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c -O2 -Wall -std=c++17 -D_GNU_SOURCE -DCOUCH_PS4 \
    -isysroot "$T" -isystem "$T/include/c++/v1" -isystem "$T/include" -o "$o" "$f"
done
llvm ld.lld -m elf_x86_64 -pie --script "$T/link.x" --eh-frame-hdr -L"$T/lib" "${OBJS[@]}" -o "$B/app.elf" \
  -lc -lkernel -lc++ -lSceVideoOut -lSceUserService -lScePad -lSceSysmodule -lSceSystemService $LIBS "$T/lib/crt1.o"
# Clock 1 is CPU time on the PS4, so timing must not go through clock_gettime (see README, clock trap).
if nm "$B/capture.o" | grep -q clock_gettime || ! nm "$B/capture.o" | grep -q sceKernelGetProcessTime; then
  echo "capture.o uses the wrong clock" >&2; exit 1
fi
"$FSELF" -in="$B/app.elf" -out="$B/app.oelf" --eboot "$P/eboot.bin" --paid 0x3800000000000011

g++ -O2 -std=c++17 -o "$B/preview" tools/preview.cpp src/common/canvas.cpp -lpthread
"$B/preview" "$PHASE" assets/fonts/Gontserrat-Regular.ttf "$P/sce_sys/icon0.png" "$B/screen-preview.png"
# OpenOrbis's own open-source stub modules (source: toolchain src/modules)
cp "$T"/src/modules/{libc,libSceFios2}.prx "$P/sce_module/"
cp "$T/src/modules/right.sprx" "$P/sce_sys/about/"
cp assets/fonts/* "$P/assets/fonts/"

SFO="$P/sce_sys/param.sfo"
sfo() { pkgtool sfo_setentry "$SFO" "$1" --type "$2" --maxsize "$3" --value "$4"; }
pkgtool sfo_new "$SFO"
sfo APP_TYPE Integer 4 1;            sfo APP_VER Utf8 8 "$VERSION"
sfo ATTRIBUTE Integer 4 0;           sfo CATEGORY Utf8 4 gd
sfo CONTENT_ID Utf8 48 "$CONTENT_ID"; sfo DOWNLOAD_DATA_SIZE Integer 4 0
sfo SYSTEM_VER Integer 4 0;          sfo TITLE Utf8 128 "$TITLE"
sfo TITLE_ID Utf8 12 "$TITLE_ID";    sfo VERSION Utf8 8 "$VERSION"

cd "$P"
FILES="$(find . -type f | sed 's|^\./||' | sort | tr '\n' ' ')"
"$BIN/create-gp4" -out app.gp4 --content-id="$CONTENT_ID" --files "$FILES"
pkgtool pkg_build app.gp4 "$ROOT/dist"
pkgtool pkg_validate "$ROOT/dist/$CONTENT_ID.pkg"
cd "$ROOT/dist"; ls -l "$CONTENT_ID.pkg"; sha256sum "$CONTENT_ID.pkg"
