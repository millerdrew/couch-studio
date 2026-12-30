#!/usr/bin/env bash
# Installs the build tools into .tools/ (no root needed). Ubuntu x86_64, or macOS with Homebrew (llvm@18) and Rosetta.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; TOOLS="$ROOT/.tools"
VER=v0.5.4; SHA=3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526
mkdir -p "$TOOLS/dl/debs" "$TOOLS/openorbis" "$TOOLS/root"
sha256() { if command -v sha256sum >/dev/null; then sha256sum -c; else shasum -a 256 -c; fi; }
if [ ! -f "$TOOLS/openorbis/OpenOrbis/PS4Toolchain/link.x" ]; then
  curl -fL -o "$TOOLS/dl/oo.tar.gz" "https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/$VER/toolchain-llvm-18.tar.gz"
  echo "$SHA  $TOOLS/dl/oo.tar.gz" | sha256
  tar xzf "$TOOLS/dl/oo.tar.gz" -C "$TOOLS/openorbis"
fi
if [ "$(uname -s)" = Darwin ]; then
  # Homebrew's clang and lld 18 (as on Ubuntu) cross-compile for the PS4; the toolchain's own macOS tools are x86_64 and run under Rosetta.
  for f in /opt/homebrew/opt/llvm@18/bin/clang++ /opt/homebrew/opt/llvm@18/bin/ld.lld; do
    [ -x "$f" ] || { echo "Missing $f: run  brew install llvm@18" >&2; exit 1; }
  done
  arch -x86_64 /usr/bin/true 2>/dev/null || { echo "Rosetta is needed: softwareupdate --install-rosetta" >&2; exit 1; }
  exit 0
fi
if [ ! -x "$TOOLS/root/usr/lib/llvm-18/bin/clang" ]; then
  (cd "$TOOLS/dl/debs" && apt-get download clang-18 lld-18 libclang-common-18-dev libclang-cpp18 libclang1-18 libllvm18 libnuma1 libpfm4)
  for d in "$TOOLS"/dl/debs/*.deb; do dpkg-deb -x "$d" "$TOOLS/root"; done
fi
# PkgTool.Core bundles .NET Core 3, which needs OpenSSL 1.1. Kept out of the system; used only by build.sh.
if [ ! -f "$TOOLS/ssl11/usr/lib/x86_64-linux-gnu/libssl.so.1.1" ]; then
  curl -fL -o "$TOOLS/dl/libssl1.1.deb" http://archive.ubuntu.com/ubuntu/pool/main/o/openssl/libssl1.1_1.1.1f-1ubuntu2.24_amd64.deb
  echo "7cf39d70a639017d1dd7c8d36daa2258063608688e449fddf40ffdd46f992a78  $TOOLS/dl/libssl1.1.deb" | sha256
  mkdir -p "$TOOLS/ssl11"; dpkg-deb -x "$TOOLS/dl/libssl1.1.deb" "$TOOLS/ssl11"
fi
