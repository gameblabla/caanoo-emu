#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
OUT=${1:-/tmp/caanoo-firebird-backend-check}
rm -rf "$OUT"
mkdir -p "$OUT"

echo "[native] configure/build auto backend"
cmake -S . -B "$OUT/native" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$OUT/native" -j"${JOBS:-2}" >/dev/null

if command -v clang >/dev/null 2>&1; then
  echo "[aarch64] assemble asmcode_aarch64.S with clang -target aarch64-linux-gnu"
  clang -target aarch64-linux-gnu -c src/firebird/asmcode_aarch64.S -o "$OUT/asmcode_aarch64.o"

  echo "[armv7] assemble asmcode_arm.S with clang -target armv7-linux-gnueabihf -marm"
  clang -target armv7-linux-gnueabihf -marm -c src/firebird/asmcode_arm.S -o "$OUT/asmcode_arm.o"

  echo "[i386] assemble asmcode_x86.S with clang -target i386-linux-gnu"
  clang -target i386-linux-gnu -c src/firebird/asmcode_x86.S -o "$OUT/asmcode_x86.o"
fi

if command -v clang++ >/dev/null 2>&1; then
  echo "[aarch64] syntax/codegen check translate_aarch64.cpp with host C++ headers and __aarch64__ define"
  clang++ -std=c++17 -D__aarch64__ -Isrc/firebird -c src/firebird/translate_aarch64.cpp -o "$OUT/translate_aarch64.syntax.o"
fi

if command -v g++ >/dev/null 2>&1; then
  echo "[armv7] syntax/codegen check translate_arm.cpp with host C++ headers and ARM defines"
  g++ -std=c++17 -D__arm__ -D__ARM_ARCH_7__ -Isrc/firebird -c src/firebird/translate_arm.cpp -o "$OUT/translate_arm.syntax.o"

  echo "[i386] syntax/codegen check translate_x86.c with host C headers and __i386__ define"
  gcc -std=c11 -D__i386__ -Isrc/firebird -c src/firebird/translate_x86.c -o "$OUT/translate_x86.syntax.o"
fi

echo "backend check objects written to $OUT"
