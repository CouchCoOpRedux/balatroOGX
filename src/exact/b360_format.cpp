// balatroOGX exact number formatting and parsing.
//
// nxdk's C library cannot format floating-point numbers (%f, %e and %g print
// nothing) and its strtod() is a stub that stops the program. Balatro's Lua
// needs both all the time: every number in a Lua file goes through strtod(),
// and tostring() and string.format() go through sprintf(). Seeds go through
// string.format("%.13f", ...), so the digits have to be the same as on a PC.
//
// This file supplies b360_strtod and the b360_*printf family. The force-included
// header b360_libc.h maps the C names onto them in the Xbox build and in the
// ogx-sim test build (the PC builds keep the C library).
//
//  - Parsing is correctly rounded (Google double-conversion), so every decimal
//    string gives the same double as glibc and MSVC.
//  - Formatting works from the exact binary value of the double and rounds
//    halfway cases to even, which is what glibc does. %d, %s and the rest are
//    handled here or passed on to the C library one at a time.

#define B360_EXACT_IMPL
#include "b360_libc.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <limits.h>

#include "double-conversion/string-to-double.h"

// The C library's own snprintf, for integer and pointer conversions only.
// b360_libc.h maps snprintf to b360_snprintf, so undo that here.
#undef snprintf
#undef vsnprintf

namespace {

// ---------------------------------------------------------------------------
// Output sink with snprintf truncation rules.
struct Sink {
    char* buf;
    size_t cap;   // includes room for the terminating NUL
    size_t len;   // characters that would have been written
    void put(char c) {
        if (len + 1 < cap) buf[len] = c;
        ++len;
    }
    void put(const char* s, size_t n) {
        for (size_t i = 0; i < n; ++i) put(s[i]);
    }
    void pad(char c, int n) {
        for (int i = 0; i < n; ++i) put(c);
    }
    void finish() {
        if (cap == 0) return;
        buf[len < cap ? len : cap - 1] = '\0';
    }
};

// ---------------------------------------------------------------------------
// Exact decimal digits of a double.
//
// A finite double is m * 2^e exactly. The integer part is turned into decimal
// with a small bignum; the fraction is produced nine digits at a time by
// multiplying by 10^9. Only as many digits as needed are produced, plus a
// "sticky" flag that says whether anything non-zero is left after them.

const int kMaxDigits = 1200;          // enough for 309 integer + 400 fraction digits + slack
const int kMaxPrecision = 400;        // Lua's string.format allows at most 99

struct Digits {
    char d[kMaxDigits + 16];  // significant digits, starting at the first non-zero one
    int n;                    // how many are in d
    int decpt;                // value = 0.d[0]d[1]... * 10^decpt
    bool sticky;              // non-zero digits remain beyond d[n-1]
};

struct BigFrac {
    // Fraction F / 2^k, F < 2^k, held as little-endian 32-bit limbs.
    uint32_t limb[36];        // 2^1074 needs 34 limbs; one extra for carries
    int nlimb;
    int k;
    bool zero() const {
        for (int i = 0; i < nlimb; ++i) if (limb[i]) return false;
        return true;
    }
    // Multiply by 10^9 and return the integer part that moves above 2^k.
    uint32_t next9() {
        uint64_t carry = 0;
        for (int i = 0; i < nlimb; ++i) {
            uint64_t v = (uint64_t)limb[i] * 1000000000u + carry;
            limb[i] = (uint32_t)v;
            carry = v >> 32;
        }
        // The fraction occupies bits [0, k); the new integer part is bits
        // [k, k+30) of the (nlimb*32 + 32)-bit product.
        int w = k >> 5, b = k & 31;
        uint64_t hi;
        uint64_t lo = (w < nlimb) ? limb[w] : carry;
        uint64_t up = (w + 1 < nlimb) ? limb[w + 1] : (w + 1 == nlimb ? carry : 0);
        hi = (lo >> b) | (b ? (up << (32 - b)) : 0);
        // Clear everything at or above bit k.
        if (w < nlimb) {
            limb[w] &= b ? ((1u << b) - 1) : 0;
            for (int i = w + 1; i < nlimb; ++i) limb[i] = 0;
        }
        return (uint32_t)hi;
    }
};

// Decimal digits of a big integer m * 2^e (e >= 0), written most significant
// first into out; returns the count.
int bigIntDigits(uint64_t m, int e, char* out) {
    uint32_t limb[36];
    int n = 0;
    // m << e
    int w = e >> 5, b = e & 31;
    for (int i = 0; i < w; ++i) limb[n++] = 0;
    uint32_t lo = (uint32_t)m, hi = (uint32_t)(m >> 32);
    if (b == 0) {
        limb[n++] = lo; limb[n++] = hi;
    } else {
        limb[n++] = lo << b;
        limb[n++] = (hi << b) | (lo >> (32 - b));
        limb[n++] = hi >> (32 - b);
    }
    while (n > 0 && limb[n - 1] == 0) --n;
    // Repeated division by 10^9.
    char tmp[kMaxDigits];
    int t = 0;
    while (n > 0) {
        uint64_t rem = 0;
        for (int i = n - 1; i >= 0; --i) {
            uint64_t cur = (rem << 32) | limb[i];
            limb[i] = (uint32_t)(cur / 1000000000u);
            rem = cur % 1000000000u;
        }
        while (n > 0 && limb[n - 1] == 0) --n;
        for (int j = 0; j < 9; ++j) { tmp[t++] = (char)('0' + rem % 10); rem /= 10; }
    }
    while (t > 0 && tmp[t - 1] == '0') --t;  // strip leading zeros (stored reversed)
    for (int i = 0; i < t; ++i) out[i] = tmp[t - 1 - i];
    return t;
}

int u64Digits(uint64_t v, char* out) {
    char tmp[24];
    int t = 0;
    while (v) { tmp[t++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < t; ++i) out[i] = tmp[t - 1 - i];
    return t;
}

// Produce digits for |v| (finite, non-zero). If fixed, round to `prec` digits
// after the decimal point; otherwise round to `prec` significant digits
// (prec >= 1). Halfway cases round to even.
void exactDigits(double v, bool fixed, int prec, Digits& out) {
    uint64_t bits;
    memcpy(&bits, &v, 8);
    int E = (int)((bits >> 52) & 0x7ff);
    uint64_t m = bits & ((1ull << 52) - 1);
    int e;
    if (E == 0) e = -1074; else { m |= 1ull << 52; e = E - 1075; }

    // Trim trailing zero bits so the fraction is as short as possible.
    while (e < 0 && (m & 1) == 0) { m >>= 1; ++e; }

    out.n = 0;
    out.sticky = false;

    BigFrac fr;
    bool haveFrac = false;

    // Integer part.
    if (e >= 0) {
        if (e < 11) out.n = u64Digits(m << e, out.d);
        else out.n = bigIntDigits(m, e, out.d);
    } else {
        int k = -e;
        uint64_t ip = (k < 64) ? (m >> k) : 0;
        if (ip) out.n = u64Digits(ip, out.d);
        // Fraction bits: m mod 2^k.
        uint64_t f = (k < 64) ? (m & ((1ull << k) - 1)) : m;
        fr.k = k;
        fr.nlimb = (k >> 5) + 1;
        for (int i = 0; i < fr.nlimb; ++i) fr.limb[i] = 0;
        fr.limb[0] = (uint32_t)f;
        if (fr.nlimb > 1) fr.limb[1] = (uint32_t)(f >> 32);
        haveFrac = f != 0;
    }

    int need;  // digits wanted in d, including one guard digit
    if (out.n > 0) {
        out.decpt = out.n;
        need = (fixed ? out.decpt + prec : prec) + 1;
    } else {
        // Skip leading fraction zeros to find the first significant digit.
        int zeros = 0;
        char chunk[9];
        for (;;) {
            uint32_t c = fr.next9();
            for (int j = 8; j >= 0; --j) { chunk[j] = (char)('0' + c % 10); c /= 10; }
            int j = 0;
            while (j < 9 && chunk[j] == '0') ++j;
            if (j < 9) {
                zeros += j;
                for (int q = j; q < 9; ++q) out.d[out.n++] = chunk[q];
                break;
            }
            zeros += 9;
            if (fixed && zeros > prec + 1) {
                // Below half a unit in the last place: rounds to zero.
                out.n = 0;
                out.decpt = -zeros;
                out.sticky = true;
                return;
            }
        }
        out.decpt = -zeros;
        need = (fixed ? out.decpt + prec : prec) + 1;
        haveFrac = !fr.zero();
    }
    if (need > kMaxDigits) need = kMaxDigits;

    // More fraction digits until we have `need` of them.
    while (out.n < need && haveFrac) {
        uint32_t c = fr.next9();
        char chunk[9];
        for (int j = 8; j >= 0; --j) { chunk[j] = (char)('0' + c % 10); c /= 10; }
        for (int j = 0; j < 9 && out.n < kMaxDigits + 9; ++j) out.d[out.n++] = chunk[j];
        haveFrac = !fr.zero();
    }

    // Everything past `need` contributes only to the sticky flag.
    if (need < 0) need = 0;  // fixed mode, value far below the last place
    if (out.n > need) {
        for (int i = need; i < out.n; ++i) if (out.d[i] != '0') { out.sticky = true; break; }
        out.n = need;
    }
    if (haveFrac) out.sticky = true;
    while (out.n < need) out.d[out.n++] = '0';

    // Round to need-1 digits using d[need-1] as the guard digit.
    int keep = need - 1;
    if (keep < 0) { out.n = 0; return; }
    char g = out.d[keep];
    bool up;
    if (g > '5') up = true;
    else if (g < '5') up = false;
    else if (out.sticky) up = true;
    else up = keep > 0 ? ((out.d[keep - 1] - '0') & 1) != 0 : false;  // tie: to even
    if (g != '0') out.sticky = true;
    out.n = keep;
    if (up) {
        int i = keep - 1;
        while (i >= 0 && out.d[i] == '9') { out.d[i] = '0'; --i; }
        if (i >= 0) {
            out.d[i]++;
        } else {
            // 999.. -> 1000..: one more digit in front.
            memmove(out.d + 1, out.d, (size_t)out.n);
            out.d[0] = '1';
            out.decpt++;
            out.n++;
            if (!fixed) out.n--;  // keep the significant-digit count
        }
    }
}

// ---------------------------------------------------------------------------
// Floating-point conversions.

struct Spec {
    bool left, plus, space, alt, zero;
    int width;   // -1 if none
    int prec;    // -1 if none
    char conv;
};

void emitPadded(Sink& s, const Spec& sp, const char* sign, const char* body, size_t blen, bool allowZero) {
    size_t slen = strlen(sign);
    int padn = sp.width - (int)(slen + blen);
    if (padn < 0) padn = 0;
    if (sp.left) {
        s.put(sign, slen); s.put(body, blen); s.pad(' ', padn);
    } else if (sp.zero && allowZero) {
        s.put(sign, slen); s.pad('0', padn); s.put(body, blen);
    } else {
        s.pad(' ', padn); s.put(sign, slen); s.put(body, blen);
    }
}

void formatDouble(Sink& s, const Spec& sp, double v) {
    bool upper = sp.conv == 'F' || sp.conv == 'E' || sp.conv == 'G';
    char c = (char)(sp.conv | 0x20);  // f, e or g
    uint64_t bits;
    memcpy(&bits, &v, 8);
    bool neg = (bits >> 63) != 0;
    const char* sign = neg ? "-" : sp.plus ? "+" : sp.space ? " " : "";

    if (v != v || v - v != 0) {  // NaN or infinity
        const char* body = (v != v) ? (upper ? "NAN" : "nan") : (upper ? "INF" : "inf");
        emitPadded(s, sp, sign, body, 3, false);
        return;
    }

    int prec = sp.prec < 0 ? 6 : sp.prec;
    if (prec > kMaxPrecision) prec = kMaxPrecision;
    double a = neg ? -v : v;

    char body[kMaxDigits + 64];  // on the stack: the log thread formats too
    size_t bl = 0;
    Digits dg;

    // Lay out digits dg (value 0.d * 10^decpt) in fixed notation with fp
    // digits after the point.
    auto layoutFixed = [&](int fp, bool alt) {
        if (dg.decpt <= 0 || dg.n == 0) {
            body[bl++] = '0';
        } else {
            for (int j = 0; j < dg.decpt; ++j) body[bl++] = j < dg.n ? dg.d[j] : '0';
        }
        if (fp > 0 || alt) body[bl++] = '.';
        for (int p = 0; p < fp; ++p) {
            int j = dg.decpt + p;
            body[bl++] = (dg.n > 0 && j >= 0 && j < dg.n) ? dg.d[j] : '0';
        }
    };
    auto layoutExp = [&](int ep, bool alt, int exp10) {
        body[bl++] = dg.n > 0 ? dg.d[0] : '0';
        if (ep > 0 || alt) body[bl++] = '.';
        for (int j = 1; j <= ep; ++j) body[bl++] = j < dg.n ? dg.d[j] : '0';
        body[bl++] = upper ? 'E' : 'e';
        body[bl++] = exp10 < 0 ? '-' : '+';
        int x = exp10 < 0 ? -exp10 : exp10;
        char t[8]; int tn = 0;
        do { t[tn++] = (char)('0' + x % 10); x /= 10; } while (x);
        if (tn < 2) t[tn++] = '0';
        while (tn) body[bl++] = t[--tn];
    };

    if (c == 'f') {
        if (a == 0) { dg.n = 0; dg.decpt = 1; }
        else exactDigits(a, true, prec, dg);
        if (dg.n == 0) dg.decpt = 1;  // rounded to zero
        layoutFixed(prec, sp.alt);
    } else if (c == 'e') {
        int exp10 = 0;
        if (a == 0) { dg.n = 0; dg.decpt = 1; }
        else { exactDigits(a, false, prec + 1, dg); exp10 = dg.decpt - 1; }
        layoutExp(prec, sp.alt, exp10);
    } else {  // g
        int P = prec == 0 ? 1 : prec;
        int X;
        if (a == 0) { dg.n = 0; dg.decpt = 1; X = 0; }
        else { exactDigits(a, false, P, dg); X = dg.decpt - 1; }
        if (P > X && X >= -4) layoutFixed(P - 1 - X, sp.alt);
        else layoutExp(P - 1, sp.alt, X);
        if (!sp.alt) {
            // Remove trailing zeros of the fraction, then a bare point.
            size_t epos = bl;
            for (size_t i = 0; i < bl; ++i) if (body[i] == 'e' || body[i] == 'E') { epos = i; break; }
            size_t dot = epos;
            for (size_t i = 0; i < epos; ++i) if (body[i] == '.') { dot = i; break; }
            if (dot < epos) {
                size_t end = epos;
                while (end > dot + 1 && body[end - 1] == '0') --end;
                if (end == dot + 1) end = dot;
                memmove(body + end, body + epos, bl - epos);
                bl = end + (bl - epos);
            }
        }
    }
    emitPadded(s, sp, sign, body, bl, true);
}

// Fast path for %.<P>g of an integer with fewer than P digits: Lua's tostring
// uses %.14g and most numbers it prints are whole.
bool fastIntegerG(Sink& s, const Spec& sp, double v) {
    if (sp.width >= 0 || sp.plus || sp.space || sp.alt || (sp.conv != 'g' && sp.conv != 'G')) return false;
    int P = sp.prec < 0 ? 6 : (sp.prec == 0 ? 1 : sp.prec);
    if (P > 15) return false;
    static const double pow10[] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15};
    double a = v < 0 ? -v : v;
    if (!(a < pow10[P])) return false;
    int64_t i = (int64_t)a;
    if ((double)i != a) return false;
    if (v == 0) {
        uint64_t bits; memcpy(&bits, &v, 8);
        if (bits >> 63) s.put('-');
        s.put('0');
        return true;
    }
    char t[24];
    int n = u64Digits((uint64_t)i, t);
    if (v < 0) s.put('-');
    s.put(t, (size_t)n);
    return true;
}

// ---------------------------------------------------------------------------
// The format walker.

int formatV(Sink& s, const char* fmt, va_list ap) {
    while (*fmt) {
        if (*fmt != '%') { s.put(*fmt++); continue; }
        const char* start = fmt++;
        if (*fmt == '%') { s.put('%'); ++fmt; continue; }

        Spec sp = {false, false, false, false, false, -1, -1, 0};
        for (;; ++fmt) {
            if (*fmt == '-') sp.left = true;
            else if (*fmt == '+') sp.plus = true;
            else if (*fmt == ' ') sp.space = true;
            else if (*fmt == '#') sp.alt = true;
            else if (*fmt == '0') sp.zero = true;
            else if (*fmt == '\'') {}
            else break;
        }
        if (*fmt == '*') {
            sp.width = va_arg(ap, int);
            if (sp.width < 0) { sp.left = true; sp.width = -sp.width; }
            ++fmt;
        } else if (*fmt >= '0' && *fmt <= '9') {
            sp.width = 0;
            while (*fmt >= '0' && *fmt <= '9') sp.width = sp.width * 10 + (*fmt++ - '0');
        }
        if (*fmt == '.') {
            ++fmt;
            if (*fmt == '*') {
                sp.prec = va_arg(ap, int);
                if (sp.prec < 0) sp.prec = -1;
                ++fmt;
            } else {
                sp.prec = 0;
                while (*fmt >= '0' && *fmt <= '9') sp.prec = sp.prec * 10 + (*fmt++ - '0');
            }
        }
        // Length modifier.
        char len[3] = {0, 0, 0};
        if (*fmt == 'h' || *fmt == 'l') {
            len[0] = *fmt++;
            if (*fmt == len[0]) len[1] = *fmt++;
        } else if (*fmt == 'L' || *fmt == 'q' || *fmt == 'j' || *fmt == 'z' || *fmt == 't') {
            len[0] = *fmt++;
        }
        sp.conv = *fmt;
        if (!sp.conv) { s.put(start, (size_t)(fmt - start)); break; }
        ++fmt;

        switch (sp.conv) {
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
            double v;
            if (len[0] == 'L') v = (double)va_arg(ap, long double);
            else v = va_arg(ap, double);
            if (!fastIntegerG(s, sp, v)) formatDouble(s, sp, v);
            break;
        }
        case 's': {
            const char* str = va_arg(ap, const char*);
            if (!str) str = "(null)";
            size_t n = 0;
            if (sp.prec >= 0) { while (n < (size_t)sp.prec && str[n]) ++n; }
            else n = strlen(str);
            int padn = sp.width > (int)n ? sp.width - (int)n : 0;
            if (!sp.left) s.pad(' ', padn);
            s.put(str, n);
            if (sp.left) s.pad(' ', padn);
            break;
        }
        case 'c': {
            char ch = (char)va_arg(ap, int);
            int padn = sp.width > 1 ? sp.width - 1 : 0;
            if (!sp.left) s.pad(' ', padn);
            s.put(ch);
            if (sp.left) s.pad(' ', padn);
            break;
        }
        case 'n': {
            void* p = va_arg(ap, void*);
            if (len[0] == 'h' && len[1] == 'h') *(signed char*)p = (signed char)s.len;
            else if (len[0] == 'h') *(short*)p = (short)s.len;
            else if (len[0] == 'l' && len[1] == 'l') *(long long*)p = (long long)s.len;
            else if (len[0] == 'l') *(long*)p = (long)s.len;
            else if (len[0] == 'z') *(size_t*)p = s.len;
            else *(int*)p = (int)s.len;
            break;
        }
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': case 'p':
        case 'a': case 'A': {
            // One conversion at a time through the C library, with * resolved.
            char sub[48];
            int k = 0;
            sub[k++] = '%';
            if (sp.left) sub[k++] = '-';
            if (sp.plus) sub[k++] = '+';
            if (sp.space) sub[k++] = ' ';
            if (sp.alt) sub[k++] = '#';
            if (sp.zero) sub[k++] = '0';
            int width = sp.width;
            int extraPad = 0;
            if (width > 200) { extraPad = width - 200; width = 200; }  // keep tmp small
            if (width >= 0) k += ::snprintf(sub + k, sizeof(sub) - (size_t)k, "%d", width);
            if (sp.prec >= 0) k += ::snprintf(sub + k, sizeof(sub) - (size_t)k, ".%d", sp.prec > 200 ? 200 : sp.prec);
            if (len[0] == 'q') { sub[k++] = 'l'; sub[k++] = 'l'; }
            else { if (len[0]) sub[k++] = len[0]; if (len[1]) sub[k++] = len[1]; }
            sub[k++] = sp.conv;
            sub[k] = 0;
            char tmp[512];
            int n;
            bool isSigned = sp.conv == 'd' || sp.conv == 'i';
            if (sp.conv == 'p') n = ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, void*));
            else if (sp.conv == 'a' || sp.conv == 'A') {
                if (len[0] == 'L') n = ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, long double));
                else n = ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, double));
            }
            else if ((len[0] == 'l' && len[1] == 'l') || len[0] == 'q')
                n = isSigned ? ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, long long))
                             : ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, unsigned long long));
            else if (len[0] == 'l')
                n = isSigned ? ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, long))
                             : ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, unsigned long));
            else if (len[0] == 'j')
                n = isSigned ? ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, intmax_t))
                             : ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, uintmax_t));
            else if (len[0] == 'z')
                n = ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, size_t));
            else if (len[0] == 't')
                n = ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, ptrdiff_t));
            else
                n = isSigned ? ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, int))
                             : ::snprintf(tmp, sizeof tmp, sub, va_arg(ap, unsigned int));
            if (n < 0) n = 0;
            if (n >= (int)sizeof tmp) n = (int)sizeof tmp - 1;
            if (!sp.left) s.pad(' ', extraPad);
            s.put(tmp, (size_t)n);
            if (sp.left) s.pad(' ', extraPad);
            break;
        }
        default:
            // Unknown conversion: copy it through unchanged.
            s.put(start, (size_t)(fmt - start));
            break;
        }
    }
    return (int)s.len;
}

// ---------------------------------------------------------------------------
// Parsing.

int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
bool isSpace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int hexVal(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = lower(c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// Hexadecimal floating constant (after "0x"): hex digits, optional point and
// fraction, optional p exponent. Rounded to nearest even.
double parseHex(const char* p, const char** end, bool* ok) {
    uint64_t mant = 0;
    int exp2 = 0;
    bool any = false, sticky = false;
    for (;; ++p) {
        int h = hexVal(*p);
        if (h < 0) break;
        any = true;
        if (mant >> 60) { if (h) sticky = true; exp2 += 4; }
        else mant = (mant << 4) | (uint64_t)h;
    }
    if (*p == '.') {
        const char* q = p + 1;
        bool fracAny = false;
        for (;; ++q) {
            int h = hexVal(*q);
            if (h < 0) break;
            fracAny = true;
            if (mant >> 60) { if (h) sticky = true; }
            else { mant = (mant << 4) | (uint64_t)h; exp2 -= 4; }
        }
        if (any || fracAny) { any = true; p = q; }
    }
    if (!any) { *ok = false; return 0; }
    if (lower(*p) == 'p') {
        const char* q = p + 1;
        bool eneg = false;
        if (*q == '+' || *q == '-') { eneg = *q == '-'; ++q; }
        if (*q >= '0' && *q <= '9') {
            int x = 0;
            while (*q >= '0' && *q <= '9') { if (x < 100000) x = x * 10 + (*q - '0'); ++q; }
            exp2 += eneg ? -x : x;
            p = q;
        }
    }
    *end = p;
    *ok = true;
    if (mant == 0) return 0.0;
    // Normalise to exactly 64 significant bits, then round to 53 by hand.
    while (!(mant >> 63)) { mant <<= 1; --exp2; }
    // value = mant * 2^exp2, mant in [2^63, 2^64)
    int e = exp2 + 63;                // unbiased exponent of the leading bit
    int keep = 53;
    if (e < -1022) keep = 53 - (-1022 - e);   // subnormal: fewer bits
    if (keep < 0) keep = 0;
    int drop = 64 - keep;
    uint64_t kept = drop >= 64 ? 0 : (mant >> drop);
    uint64_t rest = drop >= 64 ? mant : (drop ? (mant << (64 - drop)) : 0);
    uint64_t half = 1ull << 63;
    if (rest > half || (rest == half && (sticky || (kept & 1)))) ++kept;  // nearest, ties to even
    // kept * 2^(exp2 + drop), built exactly from bits.
    int scale = exp2 + drop;
    double r = (double)kept;          // exact: kept <= 2^53
    // Multiply by 2^scale in steps that stay exact.
    while (scale > 0) { int s2 = scale > 1000 ? 1000 : scale; uint64_t b = (uint64_t)(1023 + s2) << 52; double f; memcpy(&f, &b, 8); r *= f; scale -= s2; }
    while (scale < 0) { int s2 = scale < -1000 ? -1000 : scale; uint64_t b = (uint64_t)(1023 + s2) << 52; double f; memcpy(&f, &b, 8); r *= f; scale -= s2; }
    return r;
}

}  // namespace

extern "C" {

int b360_vsnprintf(char* buf, size_t size, const char* fmt, va_list ap) {
    Sink s = {buf, size, 0};
    va_list cp;
    va_copy(cp, ap);
    formatV(s, fmt, cp);
    va_end(cp);
    s.finish();
    return s.len > (size_t)INT_MAX ? INT_MAX : (int)s.len;
}

int b360_snprintf(char* buf, size_t size, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = b360_vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int b360_vsprintf(char* buf, const char* fmt, va_list ap) {
    return b360_vsnprintf(buf, (size_t)INT_MAX, fmt, ap);
}

int b360_sprintf(char* buf, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = b360_vsnprintf(buf, (size_t)INT_MAX, fmt, ap);
    va_end(ap);
    return n;
}

double b360_strtod(const char* str, char** endptr) {
    const char* p = str;
    while (isSpace((unsigned char)*p)) ++p;
    bool neg = false;
    const char* signStart = p;
    if (*p == '+' || *p == '-') { neg = *p == '-'; ++p; }

    double result = 0.0;
    const char* end = str;  // no conversion unless something matches

    if (lower(p[0]) == 'i' && lower(p[1]) == 'n' && lower(p[2]) == 'f') {
        end = p + 3;
        static const char tail[] = "inity";
        int j = 0;
        while (j < 5 && lower(end[j]) == tail[j]) ++j;
        if (j == 5) end += 5;
        result = HUGE_VAL;
    } else if (lower(p[0]) == 'n' && lower(p[1]) == 'a' && lower(p[2]) == 'n') {
        end = p + 3;
        if (*end == '(') {
            const char* q = end + 1;
            while ((*q >= '0' && *q <= '9') || (lower(*q) >= 'a' && lower(*q) <= 'z') || *q == '_') ++q;
            if (*q == ')') end = q + 1;
        }
        // glibc returns a positive quiet NaN for "nan" and negates it for "-nan".
        uint64_t b = 0x7ff8000000000000ull;
        memcpy(&result, &b, 8);
    } else if (p[0] == '0' && lower(p[1]) == 'x') {
        bool ok = false;
        const char* hend = p + 2;
        double h = parseHex(p + 2, &hend, &ok);
        if (ok) { result = h; end = hend; }
        else { result = 0.0; end = p + 1; }  // "0x" with no digits parses as 0
    } else {
        // Decimal: find the extent by C rules, then convert exactly.
        const char* q = p;
        bool digits = false;
        while (*q >= '0' && *q <= '9') { ++q; digits = true; }
        if (*q == '.') {
            const char* r = q + 1;
            bool fd = false;
            while (*r >= '0' && *r <= '9') { ++r; fd = true; }
            if (digits || fd) { q = r; digits = true; }
        }
        if (digits) {
            if (lower(*q) == 'e') {
                const char* r = q + 1;
                if (*r == '+' || *r == '-') ++r;
                if (*r >= '0' && *r <= '9') {
                    while (*r >= '0' && *r <= '9') ++r;
                    q = r;
                }
            }
            using double_conversion::StringToDoubleConverter;
            static const StringToDoubleConverter conv(
                StringToDoubleConverter::NO_FLAGS, 0.0, 0.0, nullptr, nullptr);
            int processed = 0;
            result = conv.StringToDouble(p, (int)(q - p), &processed);
            end = q;
        }
    }
    if (end == str) {
        (void)signStart;
        if (endptr) *endptr = (char*)str;
        return 0.0;
    }
    if (endptr) *endptr = (char*)end;
    return neg ? -result : result;
}

float b360_strtof(const char* str, char** endptr) {
    // Via double: this can double-round in rare cases, which is fine for the
    // float uses in the runtime (none affect the game's maths).
    return (float)b360_strtod(str, endptr);
}

double b360_atof(const char* str) {
    return b360_strtod(str, nullptr);
}

}  // extern "C"
