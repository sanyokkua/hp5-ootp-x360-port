#!/bin/bash
# The players' DMG holds no game code and no game data. Fails on:
#   - the disc's files by name (*.xex, *.big, *.xmv, *.wmv, $SystemUpdate, *.iso) or the recompiled code by name
#     (ppc_recomp.*, ppc_func_mapping.cpp, ppc_config.h, libNfsmwRecompLib.a) or the game's program (the app's
#     Contents/MacOS/hpootp) or the decrypted image (image.bin), or an icon (*.icns: the game's icon is made from the
#     player's disc at install time; the DMG has none)
#   - a file with more than 50 distinct recompiled function names (sub_8XXXXXXX): the runtime refers to the game's
#     functions by address, so its files name at most 1 (hp5.toml; 0.0.1's kit); a recompiled .cpp names hundreds to
#     thousands, ppc_recomp_shared.h every one: recompiled code under another name
#   - any file with the SHA-256 of a disc file (the manifest's 7 files; game-hp5/files/$SystemUpdate's when present)
#     or of a file XenonRecomp makes (the kit's recomp/ppc.sha256)
#   - two or more of 1024 64-byte windows of the decrypted default.xex's .text (game-hp5/survey/image.bin, the
#     loaded image: the XEX on the disc is encrypted and compressed, so its own bytes would say nothing; windows of
#     padding are skipped) in one file
#   - this Mac's home folder path (the builder's)
# Adapted from the HP Xbox ports' test (itself from HP2's and NFSU2Deadware's, MIT).   tests/dmg_no_game_code.sh <dmg>
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DMG="$1"; MNT="$(mktemp -d "${TMPDIR:-/tmp}/hp5dmg.XXXXXX")"
hdiutil attach -quiet -nobrowse -readonly -mountpoint "$MNT" "$DMG"
trap 'hdiutil detach -quiet "$MNT"; rmdir "$MNT"' EXIT
fail=0
bad() { echo "FAIL: $1"; fail=1; }
while IFS= read -r f; do bad "a game file by name: ${f#$MNT/}"; done < <(find "$MNT" \( -iname '*.xex' -o -iname '*.big' \
  -o -iname '*.xmv' -o -iname '*.wmv' -o -iname '$SystemUpdate' -o -iname '*.iso' -o -name 'ppc_recomp.*' \
  -o -name ppc_func_mapping.cpp -o -name ppc_config.h -o -name 'libNfsmwRecompLib*' -o -iname image.bin \
  -o -path '*.app/Contents/MacOS/hpootp' -o -path '*.app/Contents/MacOS/SpeedBreaker' -o -iname '*.icns' \) -not -path "$MNT/Applications/*")
python3 -I - "$MNT" "$ROOT" <<'PY' || fail=1
import glob, hashlib, os, re, struct, sys
mnt, root = sys.argv[1], sys.argv[2]
def files(top):
    for d, dirs, names in os.walk(top):
        if d.startswith(os.path.join(mnt, 'Applications')): continue
        for n in names:
            p = os.path.join(d, n)
            if os.path.isfile(p) and not os.path.islink(p): yield p
bad = 0
sub = re.compile(rb'sub_8[0-9A-F]{7}')
most = (0, '')
for p in files(mnt):
    n = len(set(sub.findall(open(p, 'rb').read())))
    most = max(most, (n, p[len(mnt):]))
    if n > 50:
        print('FAIL: %d recompiled function names in %s' % (n, p[len(mnt):])); bad = 1
print('most recompiled function names in one file: %d (%s)' % most)
# the disc's files and XenonRecomp's output, by SHA-256
known = {}
man = open(os.path.join(root, 'runtime', 'install', 'manifest_hp5.inc')).read()
for name, sha in re.findall(r'MANIFEST_FILE\("([^"]+)", \d+ull, "([0-9a-f]{64})"\)', man):
    known[sha] = 'the disc\'s ' + name
upd = os.path.join(root, 'game-hp5', 'files', '$SystemUpdate')
for p in glob.glob(os.path.join(upd, '**', '*'), recursive=True):
    if os.path.isfile(p) and os.path.getsize(p) >= 64:
        known[hashlib.sha256(open(p, 'rb').read()).hexdigest()] = 'the disc\'s ' + os.path.relpath(p, upd)
for p in glob.glob(os.path.join(mnt, '*.app', 'Contents', 'Resources', 'kit', 'recomp', 'ppc.sha256')):
    for line in open(p):
        sha, name = line.split()
        known[sha] = 'recompiled ' + name
# the decrypted program's code
image = os.path.join(root, 'game-hp5', 'survey', 'image.bin')
windows = []
if os.path.isfile(image):
    d = open(image, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3C)[0]
    n, opt = struct.unpack_from('<H', d, pe + 6)[0], struct.unpack_from('<H', d, pe + 20)[0]
    code = b''
    for i in range(n):
        _, vsize, va, _, _, _, _, _, _, flags = struct.unpack_from('<8sIIIIIIHHI', d, pe + 24 + opt + i * 40)
        if flags & 0x20000020:                     # code / executable
            code += d[va:va + vsize]
    # 1024 windows spread over the code (one every ~6 KB), each with real content: a window of padding matches any
    # binary and says nothing.
    NWIN = 1024
    step = max(64, len(code) // NWIN)
    for start in range(0, len(code) - 64, step):
        for i in range(start, min(start + step, len(code) - 64), 16):
            if len(set(code[i:i + 64])) >= 24:
                windows.append(code[i:i + 64])
                break
    windows = windows[:NWIN]
else:
    print('note: no game-hp5/survey/image.bin here: the code-window check was skipped')
home = os.path.expanduser('~').encode()
count = 0
for p in files(mnt):
    data = open(p, 'rb').read()
    count += 1
    what = known.get(hashlib.sha256(data).hexdigest())
    if what and len(data) >= 64:
        print('FAIL: %s: %s' % (what, p[len(mnt):])); bad = 1
    hits = sum(1 for w in windows if w in data)
    if hits >= 2:
        print('FAIL: %d windows of the program\'s code in %s' % (hits, p[len(mnt):])); bad = 1
    if home in data:
        print('FAIL: this Mac\'s home path in', p[len(mnt):]); bad = 1
print('checked: %d files; %d known hashes; %d code windows (%d KB of .text)' % (count, len(known), len(windows),
      len(code) // 1024 if windows else 0))
sys.exit(bad)
PY
[ $fail -eq 0 ] && echo "dmg_no_game_code: PASS ($DMG)" || { echo "dmg_no_game_code: FAILED"; exit 1; }
