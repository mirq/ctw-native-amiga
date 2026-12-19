#!/bin/sh
# Runs the game's --trace test mode on the PC build (build-host/, `make HOST=1`) and on the m68k build under vamos
# (build-vamos/, `make VAMOS=1`) with the same scenario, and compares the output line for line: player, weapon,
# cars, peds, pickups, money, world blocks. Identical output means the m68k port computes the same game as the PC.
#
#   tools/compare_trace.sh NAME [game options...]     e.g. tools/compare_trace.sh walk --frames 120 --walk 0 1
#
# Data: ../port/data (scripts/setup_game.py output). Outputs and the diff: $OUT/NAME.{pc,m68k,diff} (OUT defaults to
# /tmp/ctw-trace). Exit 0 when identical. Lines beginning "GL:" or "audio" (renderer / sound-device notes) are
# ignored; the order of stdout and stderr lines differs between the two (vamos prints a program's stderr on its
# stdout), so both outputs are compared sorted as well as the per-tick lines ("f NNN ...") in order.
set -u
cd "$(dirname "$0")/.." || exit 2
NAME=$1; shift
OUT=${OUT:-/tmp/ctw-trace}
DATA=$(cd ../port/data && pwd) || { echo "no ../port/data"; exit 2; }
PORT=$(cd ../port && pwd)
mkdir -p "$OUT/nomods" "$OUT/saves"
[ -x build-host/GTACTW-headless ] || { echo "build it: make HOST=1"; exit 2; }
[ -x build-vamos/GTACTW-headless ] || { echo "build it: make VAMOS=1"; exit 2; }

build-host/GTACTW-headless --data "$DATA" --mods "$OUT/nomods" --shot "$OUT/$NAME.pc.bmp" --trace "$@" \
    > "$OUT/$NAME.pc.raw" 2>&1
# newlib's stdout must be a file under vamos (a pipe gives "Illegal seek")
${PYTHON:-python3} tools/vamos.py -C 68040 -H disable -m 524288 -s 512 -V "port:$PORT" -V "out:$OUT" -- \
    build-vamos/GTACTW-headless --data port:data --mods out:nomods --shot "out:$NAME.m68k.bmp" --trace "$@" \
    > "$OUT/$NAME.m68k.raw" 2> "$OUT/$NAME.vamos.log"
for side in pc m68k; do
    grep -vE '^(GL:|audio)' "$OUT/$NAME.$side.raw" | sort > "$OUT/$NAME.$side"
    grep -E '^f *[0-9]+ ' "$OUT/$NAME.$side.raw" > "$OUT/$NAME.$side.ticks"
done
if diff "$OUT/$NAME.pc" "$OUT/$NAME.m68k" > "$OUT/$NAME.diff" && \
   diff "$OUT/$NAME.pc.ticks" "$OUT/$NAME.m68k.ticks" >> "$OUT/$NAME.diff"; then
    echo "$NAME: IDENTICAL ($(wc -l < "$OUT/$NAME.pc") lines, $(wc -l < "$OUT/$NAME.pc.ticks") per-tick)"
    exit 0
fi
echo "$NAME: DIFFERENT ($OUT/$NAME.diff):"
head -6 "$OUT/$NAME.diff" | cut -c1-200
exit 1
