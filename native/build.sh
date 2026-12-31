#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
RANDOMX_TAG="${RANDOMX_TAG:-v1.2.3}"
RANDOMX_DIR="$DIR/RandomX"
BUILD_DIR="$DIR/build"

if [ ! -d "$RANDOMX_DIR" ]; then
  echo "Cloning tevador/RandomX ($RANDOMX_TAG)..."
  git clone --depth 1 --branch "$RANDOMX_TAG" https://github.com/tevador/RandomX.git "$RANDOMX_DIR"
fi

cmake -S "$DIR" -B "$BUILD_DIR" \
  -DCMAKE_BUILD_TYPE=Release \
  -DARCH="${ARCH:-native}" \
  -DRANDOMX_SRC="$RANDOMX_DIR"

cmake --build "$BUILD_DIR" --target randomx-verifier -j "$(nproc 2>/dev/null || echo 2)"
cp "$BUILD_DIR/randomx-verifier" "$DIR/randomx-verifier"
chmod +x "$DIR/randomx-verifier"
echo "Built: $DIR/randomx-verifier"
