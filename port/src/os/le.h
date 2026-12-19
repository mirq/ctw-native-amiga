// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// Little-endian data on any host. The game's files (original data and the tables setup writes) are little-endian;
// the loaders read them as raw bytes into integers, floats and structs. On a little-endian host every function here
// compiles to a plain load or to nothing; on a big-endian host (AmigaOS m68k) it swaps the bytes.
//
//   le::load<T>(p)        a T read from possibly unaligned little-endian bytes
//   le::fix(x)            x (an integer, float, enum or an array of them) read raw from a file, put in host order
//   le::fixn(p, n)        the same for n elements at p
//
// A struct read raw is fixed field by field: le::fix(s.a); le::fix(s.b); ... (bytes and char arrays need nothing).
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace le {

constexpr bool kBigEndianHost = __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__;

template <size_t N> struct UInt;
template <> struct UInt<1> { using type = uint8_t; };
template <> struct UInt<2> { using type = uint16_t; };
template <> struct UInt<4> { using type = uint32_t; };
template <> struct UInt<8> { using type = uint64_t; };

inline uint8_t swapBytes(uint8_t v) { return v; }
inline uint16_t swapBytes(uint16_t v) { return (uint16_t)(v >> 8 | v << 8); }
inline uint32_t swapBytes(uint32_t v) { return __builtin_bswap32(v); }
inline uint64_t swapBytes(uint64_t v) { return __builtin_bswap64(v); }

template <class T> inline T load(const void* p) {
    static_assert(std::is_arithmetic<T>::value || std::is_enum<T>::value, "le::load reads scalars");
    T v;
    std::memcpy(&v, p, sizeof v);
    if constexpr (kBigEndianHost && sizeof(T) > 1) {
        typename UInt<sizeof(T)>::type u;
        std::memcpy(&u, &v, sizeof u);
        u = swapBytes(u);
        std::memcpy(&v, &u, sizeof v);
    }
    return v;
}

template <class T> inline void fix(T& v) {
    if constexpr (std::is_array<T>::value) {
        for (auto& e : v) fix(e);
    } else {
        static_assert(std::is_arithmetic<T>::value || std::is_enum<T>::value, "le::fix: fix struct fields one by one");
        if constexpr (kBigEndianHost && sizeof(T) > 1) v = load<T>(&v);
    }
}

template <class T> inline void fixn(T* p, size_t n) {
    if constexpr (kBigEndianHost && sizeof(T) > 1)
        for (size_t i = 0; i < n; ++i) fix(p[i]);
}

// n 16-bit little-endian values stored as bytes at p (e.g. texels in a byte buffer), put in host order in place:
// swaps byte pairs on a big-endian host, without accessing the bytes as uint16_t.
inline void fixBytes16(uint8_t* p, size_t n) {
    if constexpr (kBigEndianHost)
        for (size_t i = 0; i < n; ++i, p += 2) {
            const uint8_t t = p[0];
            p[0] = p[1];
            p[1] = t;
        }
}

}  // namespace le
