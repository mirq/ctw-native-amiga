/* SPDX-License-Identifier: GPL-3.0-only
 * See LICENSE in the repository root.
 * Force-included (-include) into every file of a VAMOS=1 build: vamos' 68k core (amitools 0.8.1) executes the
 * 68040/68060 FPU square roots FSSQRT / FDSQRT as plain moves (sqrt(x) == x). GCC emits them for sqrt, sqrtf and
 * libstdc++'s std::sqrt (which calls __builtin_sqrt / __builtin_sqrtf directly, so -fno-builtin-sqrt alone is not
 * enough). Release builds keep them: the 68060 runs them in hardware. See vamos_sqrt.cpp. */
#ifndef CTW_AMIGA_VAMOS_SQRT_H
#define CTW_AMIGA_VAMOS_SQRT_H
#ifdef __cplusplus
extern "C" {
#endif
double ctw_vamos_sqrt(double);
float ctw_vamos_sqrtf(float);
#ifdef __cplusplus
}
#endif
#define __builtin_sqrt ctw_vamos_sqrt
#define __builtin_sqrtf ctw_vamos_sqrtf
#endif
