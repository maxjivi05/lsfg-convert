#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
[ $# -eq 1 ] || { echo "usage: build-android.sh <NDK folder>" >&2; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd)
bin=$1/toolchains/llvm/prebuilt/linux-x86_64/bin
deps=$root/third_party/ps5-opengl/third_party
tree=$deps/psbc-android
cc=$bin/aarch64-linux-android29-clang
if [ ! -d "$tree" ]; then
    cp -r "$deps/opengnm-psbc" "$tree"
    find "$tree" -type f \( -name '*.o' -o -name '*.a' \) -delete
fi
mkdir -p "$root/build"
sed -e "s#^CC=.*#CC=$cc#" -e "s#^CXX=.*#CXX=$cc++#" \
    -e 's/-O2 -g/-Os -fPIC -ffunction-sections -fdata-sections -DHAVE___BUILTIN_FFS=1 -DHAVE___BUILTIN_FFSLL=1/' \
    -e 's/-DBLAKE3_NO_SSE2/-DBLAKE3_USE_NEON=0 -DBLAKE3_NO_SSE2/' \
    "$root/third_party/ps5-opengl/toolchain/opengnm-psbc-host.mak" > "$root/build/android.mak"
make -C "$tree" CONFIG="$root/build/android.mak" AR="$bin/llvm-ar" -j"$(nproc)" libpsbc.a
cd "$root"
"$cc" -Os -c -o build/convert_cli.arm64.o src/convert_cli.c
"$cc++" -Os -std=c++17 -ffunction-sections -fdata-sections -static-libstdc++ -Ibuild/gen -I"$tree/libpsbc" \
    -Wl,--gc-sections -s -o build/lsfg-convert-arm64 build/convert_cli.arm64.o src/lsfg_convert.cpp src/compile.cpp \
    src/graph.cpp src/dll.cpp src/spirv_rewrite.cpp "$tree/libpsbc.a" -lm -llog
