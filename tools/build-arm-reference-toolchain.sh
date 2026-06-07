#!/usr/bin/env bash
set -euo pipefail

# Optional reference-toolchain helper.
# This is not needed to build caanoo-layer itself. It exists for auditing ARM
# libstdc++/glibc symbols and layouts against the source tarballs supplied with
# this project. It intentionally installs into a local prefix.

ROOT=${ROOT:-$PWD/toolchain-work}
SRC=${SRC:-/mnt/data}
PREFIX=${PREFIX:-$ROOT/prefix}
TARGET=${TARGET:-arm-linux-gnueabi}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 2)}

mkdir -p "$ROOT/src" "$ROOT/build" "$PREFIX"
cd "$ROOT/src"

extract_once() {
  local archive=$1
  local marker=$2
  if [[ ! -e $marker ]]; then
    tar -xf "$archive"
  fi
}

extract_once "$SRC/binutils-2.46.0.tar.xz" binutils-2.46.0
extract_once "$SRC/gcc-8.5.0.tar.xz" gcc-8.5.0
extract_once "$SRC/gmp-6.3.0.tar.xz" gmp-6.3.0
extract_once "$SRC/mpfr-4.2.2.tar.xz" mpfr-4.2.2
extract_once "$SRC/mpc-1.4.1.tar.xz" mpc-1.4.1
extract_once "$SRC/glibc-2.9.tar.gz" glibc-2.9

ln -snf ../gmp-6.3.0 gcc-8.5.0/gmp
ln -snf ../mpfr-4.2.2 gcc-8.5.0/mpfr
ln -snf ../mpc-1.4.1 gcc-8.5.0/mpc

mkdir -p "$ROOT/build/binutils"
cd "$ROOT/build/binutils"
"$ROOT/src/binutils-2.46.0/configure" --target="$TARGET" --prefix="$PREFIX" --disable-nls --disable-werror
make -j"$JOBS"
make install

cat <<MSG

Binutils installed to $PREFIX.

A complete glibc 2.9 + GCC 8.5 cross compiler may require source patches on
modern hosts. For this runner, use the toolchain as a reference artifact only;
the implemented path is ARM ABI thunks in src/layer/cxx_abi.cpp, not direct
linkage between ARM code and host libstdc++.
MSG
