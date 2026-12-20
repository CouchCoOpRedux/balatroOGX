#!/bin/sh
# Builds a Balatro OGX release from a clean checkout and packs it:
#
#   tools/ogx/package_release.sh [OUTDIR]
#
# Needs nxdk (NXDK_DIR, default ../xbox/nxdk) and a working tree with no
# uncommitted changes (the build records the commit). Makes, in OUTDIR
# (default out/release):
#
#   BalatroOGX-<version>.zip         default.xbe, README.txt, LICENSE.txt,
#                                    THIRD_PARTY.txt and licenses/
#   balatroOGX-<version>-source.zip  the source at that commit (git archive)
#   SHA256SUMS.txt
set -e

R=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${1:-$R/out/release}
NXDK_DIR=${NXDK_DIR:-$R/../xbox/nxdk}
VERSION=$(cat "$R/tools/release/VERSION_OGX")
NAME=BalatroOGX-$VERSION

cd "$R"
if [ -n "$(git status --porcelain --untracked-files=no)" ]; then
    echo "uncommitted changes: commit them first (the build records the commit)" >&2
    exit 1
fi
COMMIT=$(git rev-parse --short HEAD)

# A clean build: our objects, and nxdk's, made again.
eval "$("$NXDK_DIR/bin/activate" -s)"
make -f Makefile.nxdk clean >/dev/null 2>&1 || true
find src third_party -name '*.obj' -delete
find src third_party -name '*.d' -delete
rm -f bin/default.xbe
make -f Makefile.nxdk -j"$(nproc)" NXDK_DIR="$NXDK_DIR"
strings bin/default.xbe | grep -q "$COMMIT" || { echo "default.xbe doesn't name commit $COMMIT" >&2; exit 1; }

# The release folder. Text files get CRLF line ends, for Notepad.
STAGE=$OUT/$NAME
rm -rf "$STAGE"
mkdir -p "$STAGE/licenses"
crlf() { sed 's/\r*$/\r/' "$1" > "$2"; }
cp bin/default.xbe "$STAGE/"
sed "s/{VERSION}/$VERSION/" tools/release/README_OGX.txt > "$STAGE/README.tmp"
crlf "$STAGE/README.tmp" "$STAGE/README.txt"
rm "$STAGE/README.tmp"
crlf LICENSE "$STAGE/LICENSE.txt"
crlf THIRD_PARTY.md "$STAGE/THIRD_PARTY.txt"
L=$STAGE/licenses
crlf third_party/lua/COPYRIGHT "$L/Lua.txt"
sed -n '1,30p' third_party/luabitop/bit.c > "$L/LuaBitOp.tmp" && crlf "$L/LuaBitOp.tmp" "$L/LuaBitOp.txt" && rm "$L/LuaBitOp.tmp"
crlf third_party/stb/LICENSE "$L/stb.txt"
crlf third_party/miniz/LICENSE "$L/miniz.txt"
crlf third_party/double-conversion/LICENSE "$L/double-conversion.txt"
crlf third_party/aor_math/LICENSE "$L/ARM-optimized-routines.txt"
crlf third_party/fdlibm_trig/LICENSE "$L/fdlibm-openlibm.txt"
for f in MIT Apache-2.0 CC0-1.0 NCSA; do
    crlf "$NXDK_DIR/LICENSES/$f.txt" "$L/nxdk-$f.txt"
done
crlf "$NXDK_DIR/lib/sdl/SDL2/COPYING.txt" "$L/SDL2.txt"
crlf "$NXDK_DIR/lib/libcxx/LICENSE.TXT" "$L/libcxx.txt"

cd "$OUT"
rm -f "$NAME.zip" "balatroOGX-$VERSION-source.zip" SHA256SUMS.txt
zip -qr "$NAME.zip" "$NAME"
git -C "$R" archive --format=zip --prefix="balatroOGX-$VERSION/" -o "$OUT/balatroOGX-$VERSION-source.zip" HEAD
sha256sum "$NAME.zip" "balatroOGX-$VERSION-source.zip" > SHA256SUMS.txt
echo "$NAME from $COMMIT:"
ls -l "$OUT"
