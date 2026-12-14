#!/bin/sh
# Builds libnxi.so (the interpreter + shim.cpp) for interp_difftest.py. Linux / WSL, clang++ or g++.
#   build.sh [OUT_DIR]                      every group
#   GROUPS="int fp" build.sh OUT_DIR        interp.cpp and these groups only (the others decode nothing), so a group can be
#                                           built and tested while another group's file is being written
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
out=${1:-$root/build/interp_difftest}
src=$root/runtime/src/core/interp
files="$src/interp.cpp"
for g in ${GROUPS:-int ldst fp simd_a simd_b}; do files="$files $src/interp_$g.cpp"; done
mkdir -p "$out"
${CXX:-clang++} -std=c++20 -O1 -g -fPIC -shared -mfma -mcx16 -msse4.2 -fno-strict-aliasing -Wall -Wno-unused-function \
    -I"$root/recomp/include" "$here/shim.cpp" $files -o "$out/libnxi.so"
echo "$out/libnxi.so"
