// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The on-screen frame-rate meter's text (Game::drawFps, a port addition; on by default in the Amiga build only,
// CTW_SHOW_FPS). fps is the display rate smoothed by Game::render; ms is 1000 / that mean, not the worst frame.
#pragma once
#include <cstddef>
#include <cstdio>

#ifndef CTW_SHOW_FPS
#define CTW_SHOW_FPS 0
#endif

// "31 fps  32.3 ms", "0.3 fps" with one decimal under 10 fps (a slow machine reads "0" otherwise), or "-- fps" before
// the first measurement. Fixed field widths keep the box from jumping.
inline int FpsLabel(char* out, size_t size, float fps) {
    if (!(fps > 0.f)) return snprintf(out, size, "-- fps");
    if (fps < 9.95f) return snprintf(out, size, "%3.1f fps %5.1f ms", fps, 1000.f / fps);
    return snprintf(out, size, "%3.0f fps %5.1f ms", fps, 1000.f / fps);
}
