#!/bin/sh
# Build tools/peek/peek (static aarch64 Linux ELF, no libc) on the Mac.
set -e
cd "$(dirname "$0")"
clang -target aarch64-linux-gnu -O2 -ffreestanding -fno-stack-protector -fno-pic -nostdlib \
  -fuse-ld=lld -static -Wl,-e,_start -Wl,--build-id=none -o peek peek.c
ls -l peek
