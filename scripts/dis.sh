#!/bin/sh
# dis.sh <addr> <count>: disassemble the hp5 image (game-hp5/survey/image.bin) with llvm-mc.
a=$(( $1 )); n=${2:-16}
xxd -s $((a-0x82000000)) -l $((n*4)) -p game-hp5/survey/image.bin | tr -d '\n' | sed 's/../0x& /g' | \
  /opt/homebrew/opt/llvm/bin/llvm-mc --disassemble -triple=powerpc64 -mcpu=pwr7 2>/dev/null | grep -v '^\s*\.text' | \
  awk -v a=$a '{printf "%08X %s\n", a+4*(NR-1), $0}'
