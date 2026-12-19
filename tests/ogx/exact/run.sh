#!/bin/sh
# Checks src/exact against the host's glibc (docs/OGX.md, "Exact maths"):
#   format_test  snprintf/strtod: 64-bit, then 32-bit x87 like the Xbox;
#                expect "0/11200032 differ" from both
#   math_check   pow/exp/log/log10/sin/cos as 32-bit x87 against 64-bit
#                glibc; expect a few last-bit differences (see OGX.md)
# Needs gcc/g++ with 32-bit support (gcc-multilib, g++-multilib).
set -e
here=$(cd "$(dirname "$0")" && pwd); R=$(cd "$here/../../.." && pwd)
t=${TMPDIR:-/tmp}/b360_exact_test; mkdir -p "$t"
DC="$R/third_party/double-conversion"/*.cc
AOR="$R/third_party/aor_math"
MATH="$R/src/exact/b360_math.c $R/third_party/fdlibm_trig/b360_trig.c $AOR/exp.c $AOR/log.c $AOR/pow.c $AOR/exp_data.c $AOR/log_data.c $AOR/pow_log_data.c $AOR/math_err.c"
g++ -O2 -I"$R/src/exact" -I"$R/third_party" "$here/format_test.cpp" "$R/src/exact/b360_format.cpp" $DC -o "$t/fmt64"
g++ -m32 -march=pentium3 -mfpmath=sse -O2 -I"$R/src/exact" -I"$R/third_party" "$here/format_test.cpp" "$R/src/exact/b360_format.cpp" $DC -o "$t/fmt32"
echo "format, 64-bit:"; "$t/fmt64" | tail -1
echo "format, 32-bit x87:"; "$t/fmt32" | tail -1
gcc -O2 "$here/math_ref.c" -lm -o "$t/ref" && "$t/ref" > "$t/ref.bin"
gcc -m32 -march=pentium3 -mfpmath=sse -O2 -DHAVE_FAST_FMA=0 -I"$AOR" "$here/math_check.c" $MATH -lm -o "$t/chk" 2>/dev/null
echo "maths, 32-bit x87 against 64-bit glibc:"; "$t/chk" < "$t/ref.bin" | grep differ
