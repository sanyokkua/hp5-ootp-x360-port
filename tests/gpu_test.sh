#!/bin/bash
# SPDX-License-Identifier: MIT
# Tests of the GPU part, and the player for captured frames.   gpu_test.sh <build folder> [unit|metal|play]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; root="$(dirname "$here")"; out="${1:?usage: gpu_test.sh <build folder> [unit|metal|play]}"; what="${2:-all}"
gpu="$root/engine/x360/gpu"; mkdir -p "$out/obj"
flags=(-std=c++20 -O2 -g -mcpu=apple-m1 -mmacosx-version-min=15.0 -fno-strict-aliasing -Wall -Wextra -Wno-parentheses -Wno-missing-field-initializers -Wno-unused-parameter)
frameworks=(-framework Metal -framework Foundation -framework QuartzCore)
newest="$(find "$here" "$root/engine/x360" \( -name '*.h' -o -name '*.inc' \) -newer "$out/obj/stamp" 2>/dev/null | head -1 || true)"
[ -f "$out/obj/stamp" ] && [ -z "$newest" ] || { rm -f "$out"/obj/*.o; touch "$out/obj/stamp"; }

pids=()
object() { # source files: an object each, in parallel, only when older than its source
  for s in "$@"; do
    o="$out/obj/$(basename "$s").o"
    [ "$o" -nt "$s" ] && continue
    extra=(); [[ "$s" == *.mm ]] && extra=(-fobjc-arc)
    clang++ "${flags[@]}" ${extra[@]+"${extra[@]}"} -c "$s" -o "$o" & pids+=($!)
  done
}
finish() { for p in ${pids[@]+"${pids[@]}"}; do wait "$p"; done; pids=(); }
link() { local to="$1"; shift; local list=(); for s in "$@"; do list+=("$out/obj/$(basename "$s").o"); done; clang++ "${list[@]}" "${frameworks[@]}" -o "$out/$to"; }

base=("$here/gpu_support.cpp" "$root/engine/x360/kernel/memory.cpp" "$gpu"/{texture_layout,draw_state,primitives,command_processor,capture,guest_pages}.cpp "$gpu"/{ucode,disc_shaders}.cpp "$gpu"/{debug,metal_queue,stats}.mm)
drawing=("$gpu"/{shaders,pipeline_build,prepare,textures,edram,occlusion,renderer}.mm)
translator=("$gpu"/shader_msl.cpp)

object "${base[@]}"
if [ "$what" = all ] || [ "$what" = unit ]; then object "$here/gpu_unit_test.cpp"; fi
if [ "$what" != unit ]; then object "${drawing[@]}"; fi
if [ "$what" = all ] || [ "$what" = metal ]; then 
  object "$here/gpu_metal_test.mm" "${translator[@]}"
  o="$out/obj/gpu_metal_test_real.mm.o"
  [ "$o" -nt "$here/gpu_metal_test.mm" ] || { clang++ "${flags[@]}" -fobjc-arc -DREAL_TRANSLATOR -c "$here/gpu_metal_test.mm" -o "$o" & pids+=($!); }
fi
if [ "$what" = all ] || [ "$what" = play ]; then object "$here"/gpu_play.mm; [ "$what" = all ] || object "${translator[@]}"; fi
finish
if [ "$what" = all ] || [ "$what" = unit ]; then link gpu_unit_test "${base[@]}" "$here/gpu_unit_test.cpp"; "$out/gpu_unit_test"; fi
if [ "$what" = all ] || [ "$what" = metal ]; then link gpu_metal_test "${base[@]}" "${drawing[@]}" "$here/gpu_metal_test.mm"; "$out/gpu_metal_test" "$out"
  app="$out/gpu_metal_test.app/Contents"; rm -rf "$out/gpu_metal_test.app"; mkdir -p "$app/MacOS"     # and as an app: Metal then works in other folders
  cp "$out/gpu_metal_test" "$app/MacOS/"; plutil -create xml1 "$app/Info.plist"; plutil -insert CFBundleIdentifier -string local.gpu-metal-test "$app/Info.plist"
  plutil -insert CFBundleExecutable -string gpu_metal_test "$app/Info.plist"; "$app/MacOS/gpu_metal_test" "$out"
  link gpu_translated_test "${base[@]}" "${drawing[@]}" "${translator[@]}" gpu_metal_test_real.mm; "$out/gpu_translated_test" "$out"
fi
if [ "$what" = all ] || [ "$what" = play ]; then link gpu_play "${base[@]}" "${drawing[@]}" "${translator[@]}" "$here/gpu_play.mm"; echo "player: $out/gpu_play"; fi
