#!/bin/sh
# Checks that the native drawing and movement draw exactly what Balatro's own
# Lua does: runs the replay (4000 frames) and the coverage run (6000 frames)
# twice each on a GFX=null build with B360_DRAW_HASH=1, once native and once
# with B360_NATIVE_DRAW/B360_NATIVE_MOVE = false, and compares the hash of
# every frame's draws (vertices, textures, shader values, blend modes).
#   tools/ogx/drawcheck.sh [binary] [game folder]
# binary: out/host-null/b360 (default) or out/ogx-sim/b360.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
BIN=$(cd "$(dirname "${1:-$ROOT/out/host-null/b360}")" && pwd)/$(basename "${1:-b360}")
GAME=${2:-${B360_GAME_DIR:-/home/claude/work/b360/game}}
OUT=${TMPDIR:-/tmp}/drawcheck
run() {   # name config frames extra
	D=$OUT/$1; rm -rf "$D"; mkdir -p "$D/save"
	sed "$4" "$2" > "$D/save/b360_config.lua"
	(cd "$D" && B360_DRAW_HASH=1 B360_GAME_DIR="$GAME" B360_SAVE_DIR="$D/save" B360_FIXED_DT=0.0667 \
		B360_FIXED_TIME=1700000000 B360_MAX_FRAMES=$3 "$BIN" > run.log 2>&1 || true)
	grep -a '^\[drawhash' "$D/run.log" > "$D/dh.txt" || true
}
OFF="B360_NATIVE_DRAW = false, B360_NATIVE_MOVE = false"
R=$ROOT/tests/ogx/replay/b360_config.lua
C=$ROOT/tests/ogx/drawcheck/coverage_config.lua
run replay_native "$R" 4000 "s/B360_DESC_SCALE = 1}/B360_DESC_SCALE = 1}/" &
run replay_lua "$R" 4000 "s/B360_DESC_SCALE = 1}/B360_DESC_SCALE = 1, $OFF}/" &
wait
run cover_native "$C" 6000 "s/EXTRA}/}/" &
run cover_lua "$C" 6000 "s/EXTRA}/$OFF}/" &
wait
fail=0
for t in replay cover; do
	n=$(wc -l < "$OUT/${t}_native/dh.txt")
	if [ "$n" -gt 0 ] && cmp -s "$OUT/${t}_native/dh.txt" "$OUT/${t}_lua/dh.txt"; then
		echo "$t: $n frames, identical"
	else
		echo "$t: DIFFERENT ($n frames; see $OUT)"; fail=1
	fi
done
exit $fail
