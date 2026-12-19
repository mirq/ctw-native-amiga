// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Only in VAMOS=1 builds (the trace comparison under vamos); vamos_sqrt.h says why. Square roots here use FSQRT.X,
// which vamos executes correctly, rounded to double. For float, through double is correctly rounded
// (53 >= 2 * 24 + 2 bits), so ctw_vamos_sqrtf equals the 68060's FSSQRT exactly. For double, extended -> double is a
// double rounding that can differ from FDSQRT in the last bit in rare halfway cases: a test-build-only deviation.
#include "vamos_sqrt.h"

extern "C" double ctw_vamos_sqrt(double x) {
    long double r;
    __asm__("fsqrt%.x %1,%0" : "=f"(r) : "f"((long double)x));
    return (double)r;
}
extern "C" float ctw_vamos_sqrtf(float x) { return (float)ctw_vamos_sqrt((double)x); }
