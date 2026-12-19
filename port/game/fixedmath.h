// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kryo.to
// See LICENSE in the repository root.
// The original's vector normalisation, bit for bit (Q12 unit vectors).
#pragma once
#include <cmath>
#include <cstdint>

// MulHigh64 without __int128, for 32-bit targets such as m68k: four unsigned 32 x 32 -> 64 partial products give
// the unsigned product's high half, then (a < 0 ? b : 0) and (b < 0 ? a : 0) are subtracted from it, which turns it
// into the signed one. Kept callable everywhere so a 64-bit host can test it against __int128.
inline int64_t MulHigh64Split(int64_t a, int64_t b) {
    const uint64_t ua = (uint64_t)a, ub = (uint64_t)b;
    const uint64_t al = (uint32_t)ua, ah = ua >> 32, bl = (uint32_t)ub, bh = ub >> 32;
    const uint64_t ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    const uint64_t mid = (ll >> 32) + (uint32_t)lh + (uint32_t)hl;   // at most 3 x (2^32 - 1): no overflow
    uint64_t high = hh + (lh >> 32) + (hl >> 32) + (mid >> 32);       // the unsigned product's high half
    if (a < 0) high -= ub;
    if (b < 0) high -= ua;
    return (int64_t)high;
}

// The high 64 bits of the signed 128-bit product a * b: the A64 SMULH the original uses for its divisions by a
// constant.
inline int64_t MulHigh64(int64_t a, int64_t b) {
#if defined(__SIZEOF_INT128__)
    return (int64_t)(((__int128)a * b) >> 64);
#else
    return MulHigh64Split(a, b);
#endif
}

// Normalise(tv2d<cFixed<20,12>>&, const tv2d&): integer square root of 4 x |v|^2, a 2^56 reciprocal, rounded >> 45.
// The original divides by |v|^2 without a check; callers keep zero vectors out.
inline void Normalise2(int32_t v[2]) {
    const int64_t l2 = (int64_t)v[0] * v[0] + (int64_t)v[1] * v[1];
    if (l2 <= 0) return;
    const uint32_t root = (uint32_t)std::sqrt((double)(uint64_t)(4 * l2));
    const int64_t k = (0x100000000000000LL / l2) * (int64_t)root;
    v[0] = (int32_t)((k * v[0] + 0x100000000000LL) >> 45);
    v[1] = (int32_t)((k * v[1] + 0x100000000000LL) >> 45);
}

// Normalise(tv3d<cFixed<20,12>>&, const tv3d&): float reciprocal square root, each component rounded half away
// from zero.
inline void Normalise3(int32_t v[3]) {
    const int64_t l2 = (int64_t)v[0] * v[0] + (int64_t)v[1] * v[1] + (int64_t)v[2] * v[2];
    if (l2 <= 0) return;
    const float inv = 1.f / std::sqrt((float)l2);
    for (int k = 0; k < 3; ++k) {
        const float f = inv * (float)v[k];
        v[k] = (int32_t)((f >= 0.f ? 0.5f : -0.5f) + f * 4096.f);
    }
}
