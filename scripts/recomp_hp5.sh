#!/bin/sh
# Recompile game-hp5/files/default.xex into ppc-hp5/ (from the repo root).
set -e
mkdir -p ppc-hp5
tools/XenonRecomp/build/XenonRecomp/XenonRecomp config/hp5/hp5.toml tools/XenonRecomp/XenonUtils/ppc_context.h > game-hp5/survey/recomp.log 2>&1 || true
grep FATAL game-hp5/survey/recomp.log | sed -E 's/[0-9A-F]{8}/X/g' | sort | uniq -c | sort -rn | head
