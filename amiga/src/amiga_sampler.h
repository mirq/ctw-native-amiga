// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The real machine's sampling profiler (CTW_SAMPLE=1): src/amiga_sampler.cpp.
#pragma once

// Starts the sampler task and calibrates it (about 0.6 s). mglProbe: an address in minigl68k's code (its
// glDrawArrays), written to the file so that tools/samples.py can place the library's symbols.
bool AmigaSampler_Start(const void* mglProbe);
// Stops it and writes T:ctw.samples.
void AmigaSampler_Stop();
