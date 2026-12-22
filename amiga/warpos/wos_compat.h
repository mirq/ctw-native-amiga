// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Included before every source of the WarpOS build (Makefile.warpos, -include): what the SDK's C library lacks.
#ifndef _WARPOS_WOS_COMPAT_H_
#define _WARPOS_WOS_COMPAT_H_

#include <sys/types.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif
// The PPC's time base, whatever the clock asked for (wos_os.cpp).
#undef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC ((clockid_t)4)
int clock_gettime(clockid_t clock, struct timespec* t);
#ifdef __cplusplus
}
#endif

#endif  // _WARPOS_WOS_COMPAT_H_
