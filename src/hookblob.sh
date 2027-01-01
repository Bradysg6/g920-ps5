#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds hookblob.inc from hookblob.c (needs LLVM's clang, ld.lld, llvm-objdump; set LLVM and LLD to their bin folders).
set -e
cd "$(dirname "$0")"
LLVM=${LLVM:-/opt/homebrew/opt/llvm/bin}; LLD=${LLD:-/opt/homebrew/opt/lld/bin}
mkdir -p ../build
"$LLVM/clang" --target=x86_64-unknown-freebsd -Wall -Wextra -Werror -Os -ffreestanding -fno-builtin -fpic -fno-jump-tables \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fcf-protection=none -mno-red-zone -mno-avx -c hookblob.c -o ../build/hookblob.o
# code pages are execute-only: nothing but .text may hold anything
if "$LLVM/llvm-objdump" -h ../build/hookblob.o | awk '$2 ~ /^\.(rodata|data|bss)/ && $3 != "00000000" {bad=1; print} END {exit !bad}'; then
  echo "hookblob: has data outside its code" >&2; exit 1; fi
"$LLD/ld.lld" --oformat=binary --image-base=0 -Ttext=0 -e 0 ../build/hookblob.o -o ../build/hookblob.bin
xxd -i < ../build/hookblob.bin > hookblob.inc
wc -c < ../build/hookblob.bin
