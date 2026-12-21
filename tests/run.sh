#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
[ $# -eq 2 ] || { echo "usage: run.sh <your .dll> <private work folder>" >&2; exit 2; }
umask 077
dll=$1
work=$2
here=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$work"
cd "$here"
python3 -I tests/scene.py make "$work/in.rgba" 960 540 6
for model in 3.1-fast 3.1 4; do
    for size in "960 540 100" "1920 1080 50" "2560 1440 50" "3840 2160 50"; do
        read -r w h flow <<< "$size"
        keep=$work/$model-$h
        build/lsfg-convert "$dll" "$w" "$h" "$keep.ngp" --model "$model" --flow "$flow" --keep "$keep" > "$keep.log" 2>&1
        build/packcheck "$keep.ngp" | tee "$keep.check"
        grep -q "check 0, open(1) 0, open(2) 0" "$keep.check"
    done
    keep=$work/$model-540
    build/packplay "$keep.ngp" "$keep" "$work/in.rgba" "$work/out.rgba" 6 0.25 0.3333333333 0.5 0.6666666667
    python3 -I tests/scene.py score "$work/out.rgba" 960 540 6 0.25 0.3333333333 0.5 0.6666666667 | tee "$keep.score"
    awk '{ if ($4 - 3 < $8) bad = 1 } END { exit bad }' "$keep.score"
done
echo passed
