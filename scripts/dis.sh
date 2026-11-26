#!/bin/sh
# dis.sh <addr> <count>: disassemble the hp5 image (game-hp5/survey/image.bin) with llvm-mc.
# llvm-mc skips words it cannot decode (padding, data): each line's encoding is
# matched to its word so those print as .long and the addresses stay right.
a=$(( $1 )); n=${2:-16}
hex=$(xxd -s $((a-0x82000000)) -l $((n*4)) -p game-hp5/survey/image.bin | tr -d '\n')
echo "$hex" | sed 's/../0x& /g' | \
  /opt/homebrew/opt/llvm/bin/llvm-mc --disassemble -triple=powerpc64 -mcpu=pwr7 -show-encoding 2>/dev/null | \
  grep -v '^\s*\.text' | awk -v a=$a -v hex="$hex" '
  { enc = $0; sub(/.*encoding: \[/, "", enc); sub(/\].*/, "", enc); gsub(/0x|,/, "", enc)
    ins = $0; sub(/[ \t]*#.*/, "", ins)
    while (substr(hex, i*8+1, 8) != enc && i*8 < length(hex)) { printf "%08X \t.long 0x%s\n", a+4*i, substr(hex, i*8+1, 8); i++ }
    printf "%08X %s\n", a+4*i, ins; i++ }
  END { while (i*8 < length(hex)) { printf "%08X \t.long 0x%s\n", a+4*i, substr(hex, i*8+1, 8); i++ } }'
