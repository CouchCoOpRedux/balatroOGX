/* balatroOGX exact maths: functions that are not taken whole from a library.
 *
 * log10 follows the formula glibc uses (sysdeps/ieee754/dbl-64/e_log10.c,
 * from Sun's fdlibm): split x = 2^k * m, then
 *   log10(x) = k*log10(2)_lo + log(m)/ln(10) + k*log10(2)_hi
 * with log() being the exact ARM routine (the same one glibc uses).
 * Written from the published formula; constants are fdlibm's. */
#include <stdint.h>
#include <string.h>

double b360_log(double);

static const double two54 = 1.80143985094819840000e+16;     /* 0x43500000 00000000 */
static const double ivln10 = 4.34294481903251816668e-01;    /* 0x3FDBCB7B 1526E50E */
static const double log10_2hi = 3.01029995663611771306e-01; /* 0x3FD34413 509F6000 */
static const double log10_2lo = 3.69423907715893078616e-13; /* 0x3D59FEF3 11F12B36 */

double b360_log10(double x)
{
    uint64_t b; memcpy(&b, &x, 8);
    int32_t hx = (int32_t)(b >> 32);
    uint32_t lx = (uint32_t)b;
    int32_t k = 0;
    if (hx < 0x00100000) {                       /* x < 2^-1022 */
        if (((hx & 0x7fffffff) | lx) == 0) return -two54 / 0.0; /* log(+-0) = -inf */
        if (hx < 0) return (x - x) / 0.0;        /* log(-#) = NaN */
        k -= 54; x *= two54;                     /* subnormal: scale up */
        memcpy(&b, &x, 8); hx = (int32_t)(b >> 32);
    }
    if (hx >= 0x7ff00000) return x + x;
    k += (hx >> 20) - 1023;
    int32_t i = (int32_t)(((uint32_t)k & 0x80000000u) >> 31);
    hx = (hx & 0x000fffff) | ((0x3ff - i) << 20);
    double y = (double)(k + i);
    b = ((uint64_t)(uint32_t)hx << 32) | (b & 0xffffffffu);
    memcpy(&x, &b, 8);
    double z = y * log10_2lo + ivln10 * b360_log(x);
    return z + y * log10_2hi;
}
