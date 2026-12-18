#!/bin/sh
# Deterministic replay: plays the same run with tests/ogx/replay's settings
# and writes its checksums (one every 25 frames) to OUT/det.txt.
#
#   tools/ogx/replay.sh OUT FRAMES [BINARY] [VAR=VALUE ...]
#
# GAME is the extracted game folder (tools/prepare_game.py; default
# /home/claude/work/b360/game). tests/ogx/replay/expected_1.0.1o.txt is the
# host build's result with Balatro 1.0.1o, 4000 frames (1x textures).
# Two builds play identically if their det.txt files are the same.
set -e
out=$1; frames=$2; bin=${3:-out/host-null/b360}
[ $# -ge 3 ] && shift 3 || shift $#
here=$(cd "$(dirname "$0")/../.." && pwd)
case $bin in /*) ;; *) bin=$here/$bin ;; esac
rm -rf "$out"
mkdir -p "$out/save"
cp "$here/tests/ogx/replay/b360_config.lua" "$out/save/"
cd "$out"
env B360_GAME_DIR="${GAME:-/home/claude/work/b360/game}" B360_SAVE_DIR="$PWD/save" \
	B360_FIXED_DT=0.0667 B360_FIXED_TIME=1700000000 B360_MAX_FRAMES="$frames" "$@" \
	"$bin" > run.log 2>&1 || { echo "run failed, see $out/run.log"; exit 1; }
grep '^\[det\]' run.log > det.txt || true
echo "$(wc -l < det.txt) checksums in $out/det.txt"
