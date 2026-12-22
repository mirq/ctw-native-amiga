// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The WarpOS platform calls the port's Amiga files use directly (the rest replace C library functions by name).
#ifndef _WARPOS_WOS_OS_H_
#define _WARPOS_WOS_OS_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
uint64_t Wos_Micros(void);        // since the first call, from the PPC's time base; never goes back
uint32_t Wos_TimeBaseRate(void);  // the rate last measured, Hz
// Called every few milliseconds while usleep waits (the sound feed, wos_audio.cpp).
void Wos_SetIdleHook(void (*hook)(void));
// Removes ENV:name and says whether it was there: a switch for a remote session ("SetEnv CTW_QUIT 1"). A 68k call.
int Wos_TakeEnvFlag(const char* name);
// Writes the PPC's cached lines over the range to memory and drops them.
void Wos_FlushData(const void* start, uint32_t bytes);
#ifdef __cplusplus
}
#endif

#endif  // _WARPOS_WOS_OS_H_
