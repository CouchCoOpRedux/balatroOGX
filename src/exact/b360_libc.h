/* balatroOGX: exact number parsing, formatting and maths.
 *
 * Force-included (-include) into every C and C++ file of the Xbox build and
 * of the ogx-sim test build. It maps the C library's floating-point text
 * functions and the maths functions Balatro's scoring depends on onto
 * balatroOGX's exact versions:
 *
 *   strtod atof strtof           -> src/exact/b360_format.cpp (double-conversion)
 *   snprintf sprintf vsnprintf
 *   vsprintf                     -> src/exact/b360_format.cpp
 *   pow exp log                  -> third_party/aor_math (ARM's routines, as in glibc)
 *   log10                        -> src/exact/b360_math.c (glibc's formula)
 *   sin cos                      -> third_party/fdlibm_trig (FreeBSD msun)
 *
 * Why: nxdk's strtod() is a stub, its printf cannot print %f/%g, and its
 * pow() goes through a float, so blind sizes would come out wrong. The
 * routines here give the same results on the console, in ogx-sim and on a PC
 * (they assume doubles rounded to 53 bits; see b360_fpu_init()).
 *
 * The standard headers are included first so their declarations are not
 * renamed; anything included later sees the b360_ names. */
#ifndef B360_LIBC_H
#define B360_LIBC_H

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#ifdef __cplusplus
#include <cstdio>
#include <cstdlib>
#include <cmath>
extern "C" {
#endif

double b360_strtod(const char* str, char** endptr);
float b360_strtof(const char* str, char** endptr);
double b360_atof(const char* str);
int b360_vsnprintf(char* buf, size_t size, const char* fmt, va_list ap);
int b360_snprintf(char* buf, size_t size, const char* fmt, ...);
int b360_vsprintf(char* buf, const char* fmt, va_list ap);
int b360_sprintf(char* buf, const char* fmt, ...);
double b360_pow(double x, double y);
double b360_exp(double x);
double b360_log(double x);
double b360_log10(double x);
double b360_sin(double x);
double b360_cos(double x);

/* Set the x87 FPU to round doubles to 53 bits (control word 0x027F), as on a
 * PC with SSE2. Call at the start of every thread that runs game code. */
static inline void b360_fpu_init(void)
{
#if defined(__i386__) || defined(_M_IX86)
    unsigned short cw = 0x027F;
    __asm__ __volatile__("fldcw %0" : : "m"(cw));
#endif
}

#ifdef __cplusplus
}
#endif

#ifndef B360_EXACT_IMPL
#define strtod b360_strtod
#define strtof b360_strtof
#define atof b360_atof
#define vsnprintf b360_vsnprintf
#define snprintf b360_snprintf
#define vsprintf b360_vsprintf
#define sprintf b360_sprintf
#define pow b360_pow
#define exp b360_exp
#define log b360_log
#define log10 b360_log10
#define sin b360_sin
#define cos b360_cos

#ifdef __cplusplus
namespace std {
using ::b360_strtod; using ::b360_strtof; using ::b360_atof;
using ::b360_vsnprintf; using ::b360_snprintf; using ::b360_vsprintf; using ::b360_sprintf;
using ::b360_pow; using ::b360_exp; using ::b360_log; using ::b360_log10;
using ::b360_sin; using ::b360_cos;
}
#endif
#endif /* B360_EXACT_IMPL */

#endif /* B360_LIBC_H */
