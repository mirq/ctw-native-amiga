#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# See LICENSE in the repository root.
"""Prepares the game data for the Amiga (68060 + Radeon 9200, minigl68k, 16-bit textures).

    prepare_amiga.py DATA OUT [--halve-world] [--check]

DATA is the output of scripts/setup_game.py (never committed), OUT a new directory. OUT is a copy of DATA (hard links
for unchanged files) in which only game.pak and dxt.bin are rewritten, so the game's loaders read it unchanged
(port/src/os/pak.cpp, dxtbin.cpp, gfx/texload.cpp). Everything stays little-endian; the Amiga loaders convert.

What is rewritten (texload.cpp's lookup: dxt.bin first, then the game.pak resource of the same id):
  * every dxt.bin texture is decoded to RGB 565 (opaque) or RGBA 4444 and stored as the game.pak resource of its id
    (replacing the PVRTC/other image there); dxt.bin is written without them (an empty offset table), so the loader
    falls through to game.pak. A texture whose id has no game.pak resource stays in dxt.bin (reported).
  * PVRTC (0x8C00-3), RGBA 5551 (0x8034) -> 565 (opaque) or 4444 (alpha); minigl68k takes 565/4444 halfwords only.
  * PNG (0xBEEF) -> raw 565/4444, which saves the zlib inflate on the 68060. Raw is larger than PNG and game.pak can
    address 4 x 256 MB (the page table is u16 pages + 4 segments), so --png auto (default) converts the smallest
    textures first until --pak-budget-mb is reached; --png raw converts all (fails when it does not fit), --png keep
    none.
  * 565, 4444 and 8-bit luminance textures are copied as they are, unless a size rule halves them.
  * music (*.mp3 at the data root) is re-encoded at --music-rate Hz mono (default 22050; 0 keeps it): the game
    decodes MP3 with minimp3 in its audio thread, and 44.1 kHz stereo took ~85% of the 68060 (measured on the
    A4000). Needs the Python package soundfile (libsndfile 1.1+ with MPEG support) for that step.
  * size rules: any texture larger than 2048 (the R200 limit) is halved until it fits. World/model textures (the ids
    only models and world blocks reference: UVs normalised, size never read) are halved until they are at most
    --world-max texels (default 512; --halve-world = 256). Textures whose pixel size the game reads (sprite sheets,
    fonts, effects, pickups, PDA...) are never halved: their ids are not in the world set.
"""
import argparse
import hashlib
import os
import shutil
import struct
import sys
import time
from collections import Counter, defaultdict

import numpy as np

PAGE = 4096
FMT_PNG = 0xBEEF
FMT_4444 = 0x8033
FMT_5551 = 0x8034
FMT_565 = 0x8363
FMT_LUM = 0x1909
FMT_LUMA = 0x190A
DXT_FMTS = (0x83F0, 0x83F1, 0x83F2, 0x83F3)
PVR_FMTS = (0x8C00, 0x8C01, 0x8C02, 0x8C03)
ALL_FMTS = (FMT_PNG, FMT_4444, FMT_5551, FMT_565, FMT_LUM, FMT_LUMA) + DXT_FMTS + PVR_FMTS
R200_MAX = 2048
PNG_SIG = b"\x89PNG\r\n\x1a\n"


# ------------------------------------------------------------------------------------------------ pixel formats
def quant565(rgba):
    """RGBA8 (h, w, 4) -> little-endian bytes of RGB 565 texels."""
    r = (rgba[..., 0].astype(np.uint32) * 31 + 127) // 255
    g = (rgba[..., 1].astype(np.uint32) * 63 + 127) // 255
    b = (rgba[..., 2].astype(np.uint32) * 31 + 127) // 255
    return ((r << 11) | (g << 5) | b).astype('<u2').tobytes()


def quant4444(rgba):
    """RGBA8 (h, w, 4) -> little-endian bytes of RGBA 4444 texels (GL_UNSIGNED_SHORT_4_4_4_4: r in the top nibble)."""
    q = (rgba.astype(np.uint32) * 15 + 127) // 255
    return ((q[..., 0] << 12) | (q[..., 1] << 8) | (q[..., 2] << 4) | q[..., 3]).astype('<u2').tobytes()


def from565(buf, w, h):
    v = np.frombuffer(buf, '<u2', w * h).astype(np.uint32).reshape(h, w)
    r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
    out = np.empty((h, w, 4), np.uint8)
    out[..., 0] = (r << 3) | (r >> 2)
    out[..., 1] = (g << 2) | (g >> 4)
    out[..., 2] = (b << 3) | (b >> 2)
    out[..., 3] = 255
    return out


def from4444(buf, w, h):
    v = np.frombuffer(buf, '<u2', w * h).astype(np.uint32).reshape(h, w)
    out = np.empty((h, w, 4), np.uint8)
    out[..., 0] = ((v >> 12) & 15) * 17
    out[..., 1] = ((v >> 8) & 15) * 17
    out[..., 2] = ((v >> 4) & 15) * 17
    out[..., 3] = (v & 15) * 17
    return out


def from5551(buf, w, h):
    v = np.frombuffer(buf, '<u2', w * h).astype(np.uint32).reshape(h, w)
    r, g, b = (v >> 11) & 31, (v >> 6) & 31, (v >> 1) & 31
    out = np.empty((h, w, 4), np.uint8)
    out[..., 0] = (r << 3) | (r >> 2)
    out[..., 1] = (g << 3) | (g >> 2)
    out[..., 2] = (b << 3) | (b >> 2)
    out[..., 3] = (v & 1) * 255
    return out


def encode16(rgba):
    """Opaque -> (0x8363, 565 bytes), otherwise (0x8033, 4444 bytes)."""
    if (rgba[..., 3] == 255).all():
        return FMT_565, quant565(rgba)
    return FMT_4444, quant4444(rgba)


def halve(rgba):
    """2x2 box filter, colour weighted by alpha so transparent texels do not bleed into the result."""
    h, w = rgba.shape[:2]
    if w % 2:
        rgba = np.concatenate([rgba, rgba[:, -1:]], axis=1)
    if h % 2:
        rgba = np.concatenate([rgba, rgba[-1:]], axis=0)
    p = rgba.astype(np.int32)
    q = p[0::2, 0::2], p[0::2, 1::2], p[1::2, 0::2], p[1::2, 1::2]
    a = sum(x[..., 3] for x in q)
    out = np.empty(q[0].shape, np.uint8)
    out[..., 3] = (a + 2) >> 2
    for c in range(3):
        plain_c = (sum(x[..., c] for x in q) + 2) >> 2
        wsum = sum(x[..., c] * x[..., 3] for x in q)
        weighted = (wsum + (a >> 1)) // np.maximum(a, 1)
        out[..., c] = np.where(a > 0, weighted, plain_c).astype(np.uint8)
    return out


def halve_to(rgba, max_dim):
    """Halves until max(w, h) <= max_dim (a dimension never goes below 1)."""
    while max(rgba.shape[:2]) > max_dim:
        h, w = rgba.shape[:2]
        if w == 1 and h == 1:
            break
        rgba = halve(rgba)
    return rgba


def halved_dims(w, h, max_dim):
    while max(w, h) > max_dim and (w > 1 or h > 1):
        w, h = (w + 1) // 2, (h + 1) // 2
    return w, h


# ------------------------------------------------------------------------------------------------ DXT
def decode_dxt(data, w, h, fmt):
    """DXT1 (0x83F0 RGB, 0x83F1 RGBA), DXT3 (0x83F2), DXT5 (0x83F3) -> RGBA8 (h, w, 4), rows top to bottom as
    the loader hands the blocks to GL. DXT1 RGB: the 3-colour mode's 4th colour is opaque black (GL_..._RGB_S3TC);
    RGBA: transparent black."""
    nbx, nby = (w + 3) // 4, (h + 3) // 4
    bsz = 8 if fmt in (0x83F0, 0x83F1) else 16
    raw = np.frombuffer(data, np.uint8, nbx * nby * bsz).reshape(nby * nbx, bsz)
    cb = raw[:, bsz - 8:]
    c0 = cb[:, 0].astype(np.int32) | cb[:, 1].astype(np.int32) << 8
    c1 = cb[:, 2].astype(np.int32) | cb[:, 3].astype(np.int32) << 8
    idx = (cb[:, 4].astype(np.uint32) | cb[:, 5].astype(np.uint32) << 8 | cb[:, 6].astype(np.uint32) << 16 |
           cb[:, 7].astype(np.uint32) << 24)

    def expand(c):
        r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
        return np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)], axis=-1)

    p0, p1 = expand(c0), expand(c1)
    four = (c0 > c1) | (fmt not in (0x83F0, 0x83F1))
    p2 = np.where(four[:, None], (2 * p0 + p1) // 3, (p0 + p1) // 2)
    p3 = np.where(four[:, None], (p0 + 2 * p1) // 3, 0)
    pal = np.stack([p0, p1, p2, p3], axis=1)                           # (blocks, 4, 3)
    sel = ((idx[:, None] >> (2 * np.arange(16, dtype=np.uint32))[None, :]) & 3).astype(np.int64)   # (blocks, 16)
    rgb = np.take_along_axis(pal, sel[:, :, None], axis=1)             # (blocks, 16, 3)
    alpha = np.full((nby * nbx, 16), 255, np.int32)
    if fmt == 0x83F1:
        alpha = np.where((~four[:, None]) & (sel == 3), 0, 255)
    elif fmt == 0x83F2:
        ab = raw[:, :8].astype(np.int32)
        nib = np.empty((nby * nbx, 16), np.int32)
        nib[:, 0::2] = ab & 15
        nib[:, 1::2] = ab >> 4
        alpha = nib * 17
    elif fmt == 0x83F3:
        a0, a1 = raw[:, 0].astype(np.int32), raw[:, 1].astype(np.int32)
        bits = np.zeros(nby * nbx, np.uint64)
        for i in range(6):
            bits |= raw[:, 2 + i].astype(np.uint64) << np.uint64(8 * i)
        ap = np.zeros((nby * nbx, 8), np.int32)
        ap[:, 0], ap[:, 1] = a0, a1
        gt = a0 > a1
        for i in range(6):
            ap[:, 2 + i] = np.where(gt, ((6 - i) * a0 + (1 + i) * a1) // 7, 0)
        for i in range(4):
            ap[:, 2 + i] = np.where(gt, ap[:, 2 + i], ((4 - i) * a0 + (1 + i) * a1) // 5)
        ap[:, 6] = np.where(gt, ap[:, 6], 0)
        ap[:, 7] = np.where(gt, ap[:, 7], 255)
        asel = ((bits[:, None] >> (np.uint64(3) * np.arange(16, dtype=np.uint64))[None, :]) & np.uint64(7)).astype(np.int64)
        alpha = np.take_along_axis(ap, asel, axis=1)
    px = np.concatenate([rgb, alpha[:, :, None]], axis=2).astype(np.uint8)          # (blocks, 16, 4)
    px = px.reshape(nby, nbx, 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(nby * 4, nbx * 4, 4)
    return np.ascontiguousarray(px[:h, :w])


# ------------------------------------------------------------------------------------------------ PVRTC1
# An exact port of DecodePVRTC in port/src/gfx/texload.cpp: the same float32 operations in the same order, so the
# decoded RGBA8 agrees with the PC's (tested against that function compiled on the host).
F = np.float32


def _twiddle(x, y, nx, ny):
    mn = min(nx, ny)
    t = np.zeros_like(x)
    bit, dst, shift = 1, 1, 0
    while bit < mn:
        t |= np.where(y & bit, dst, 0)
        t |= np.where(x & bit, dst << 1, 0)
        bit <<= 1
        dst <<= 2
        shift += 1
    return t | ((np.maximum(x, y) >> shift) << (2 * shift))


def _expand(v, bits):
    return (v.astype(F) * F(255.0)) / F((1 << bits) - 1)


def _tdiv(a, b):
    """C integer division (truncates toward zero) for b > 0."""
    return np.sign(a) * (np.abs(a) // b)


def decode_pvrtc(data, w, h, two_bpp):
    bw, bh = (8 if two_bpp else 4), 4
    nbx, nby = max(1, w // bw), max(1, h // bh)
    nb = nbx * nby
    bx = np.tile(np.arange(nbx, dtype=np.int64), nby)
    by = np.repeat(np.arange(nby, dtype=np.int64), nbx)
    src = _twiddle(bx, by, nbx, nby) * 8
    raw = np.frombuffer(data, np.uint8)
    mod = np.zeros(nb, np.uint32)
    col = np.zeros(nb, np.uint32)
    for i in range(4):
        mod |= raw[src + i].astype(np.uint32) << (8 * i)
        col |= raw[src + 4 + i].astype(np.uint32) << (8 * i)
    a = col & 0xFFFF
    b = col >> 16
    CA = np.empty((nb, 4), F)
    CB = np.empty((nb, 4), F)
    am = (a & 0x8000) != 0
    CA[:, 0] = np.where(am, _expand((a >> 10) & 31, 5), _expand((a >> 8) & 15, 4))
    CA[:, 1] = np.where(am, _expand((a >> 5) & 31, 5), _expand((a >> 4) & 15, 4))
    CA[:, 2] = np.where(am, _expand((a >> 1) & 15, 4), _expand((a >> 1) & 7, 3))
    CA[:, 3] = np.where(am, F(255.0), _expand((a >> 12) & 7, 3))
    bm = (b & 0x8000) != 0
    CB[:, 0] = np.where(bm, _expand((b >> 10) & 31, 5), _expand((b >> 8) & 15, 4))
    CB[:, 1] = np.where(bm, _expand((b >> 5) & 31, 5), _expand((b >> 4) & 15, 4))
    CB[:, 2] = np.where(bm, _expand(b & 31, 5), _expand(b & 15, 4))
    CB[:, 3] = np.where(bm, F(255.0), _expand((b >> 12) & 7, 3))

    rep = np.array([0, 3, 5, 8], np.int64)
    W = np.zeros((h, w), np.int64)
    if not two_bpp:
        modg = mod.reshape(nby, nbx)
        for py in range(4):
            for px in range(4):
                sh = 2 * (py * 4 + px)
                v = rep[((modg >> sh) & 3).astype(np.int64)]
                W[py::4, px::4] = v
    else:
        stored = np.full((h, w), -1, np.int64)
        m = mod.astype(np.uint64)
        direct = (col & 1) == 0
        for py in range(4):
            for px in range(8):
                v = np.where(((m >> np.uint64(py * 8 + px)) & np.uint64(1)) != 0, 8, 0).reshape(nby, nbx)
                dg = direct.reshape(nby, nbx)
                W[py::4, px::8][:nby, :nbx] = np.where(dg, v, W[py::4, px::8][:nby, :nbx])
        interp = ~direct
        mi = m.copy()
        b0 = (mi & np.uint64(1)) != 0
        bit20 = (mi & np.uint64(1 << 20)) != 0
        bit21 = (mi & np.uint64(1 << 21)) != 0
        s = np.where(b0, np.where(bit20, 3, 2), 1)
        mi = np.where(b0, np.where(bit21, mi | np.uint64(1 << 20), mi & ~np.uint64(1 << 20)), mi)
        mi = np.where((mi & np.uint64(2)) != 0, mi | np.uint64(1), mi & ~np.uint64(1))
        sub = s
        n = 0
        ig = interp.reshape(nby, nbx)
        for py in range(4):
            for px in range(8):
                if ((px ^ py) & 1) == 0:
                    v = rep[((mi >> np.uint64(2 * n)) & np.uint64(3)).astype(np.int64)].reshape(nby, nbx)
                    cur = stored[py::4, px::8][:nby, :nbx]
                    stored[py::4, px::8][:nby, :nbx] = np.where(ig, v, cur)
                    n += 1
        pix_interp = np.kron(ig, np.ones((4, 8), bool))[:h, :w]
        pix_sub = np.kron(sub.reshape(nby, nbx), np.ones((4, 8), np.int64))[:h, :w]
        up, down = np.roll(stored, 1, axis=0), np.roll(stored, -1, axis=0)
        left, right = np.roll(stored, 1, axis=1), np.roll(stored, -1, axis=1)
        v4 = _tdiv(up + down + left + right + 2, 4)
        v2h = _tdiv(left + right + 1, 2)
        v2v = _tdiv(up + down + 1, 2)
        fill = np.where(pix_sub == 1, v4, np.where(pix_sub == 2, v2h, v2v))
        v = np.where(stored < 0, fill, stored)
        W = np.where(pix_interp, v, W)

    ys = np.arange(h, dtype=np.int64)
    xs = np.arange(w, dtype=np.int64)
    fy = (ys.astype(F) - F(bh / 2.0)) / F(bh)
    fx = (xs.astype(F) - F(bw / 2.0)) / F(bw)
    y0 = np.floor(fy).astype(np.int64)
    x0 = np.floor(fx).astype(np.int64)
    ty = (fy - y0.astype(F))[:, None, None]
    tx = (fx - x0.astype(F))[None, :, None]
    ry0, ry1 = y0 % nby, (y0 + 1) % nby
    rx0, rx1 = x0 % nbx, (x0 + 1) % nbx
    k00 = ry0[:, None] * nbx + rx0[None, :]
    k01 = ry0[:, None] * nbx + rx1[None, :]
    k10 = ry1[:, None] * nbx + rx0[None, :]
    k11 = ry1[:, None] * nbx + rx1[None, :]
    wt = (W.astype(F) / F(8.0))[:, :, None]
    one = F(1.0)

    def bil(C):
        return (C[k00] * (one - tx) + C[k01] * tx) * (one - ty) + (C[k10] * (one - tx) + C[k11] * tx) * ty

    v = bil(CA) * (one - wt) + bil(CB) * wt
    v = np.maximum(F(0.0), np.minimum(F(255.0), v + F(0.5)))
    return np.ascontiguousarray(v.astype(np.uint8))


# ------------------------------------------------------------------------------------------------ game.pak
class PakIn:
    """game.pak reader, as port/src/os/pak.cpp (and tools/pak.py): u32 version, seg1..seg3, count, endPage; u16 page
    table at 0x18, continued at endPage * 4096; page = table[id] + 0x10000 * segment(id)."""

    def __init__(self, path):
        self.path = path
        self.f = open(path, 'rb')
        head = self.f.read(PAGE)
        if len(head) != PAGE:
            raise ValueError('game.pak: short header')
        self.version, self.s1, self.s2, self.s3, self.count, self.end = struct.unpack_from('<6I', head, 0)
        if self.count == 0 or self.count > 0x10000:
            raise ValueError('game.pak: bad count %d' % self.count)
        hdr = (self.count * 2 + 0x1017) & ~0xFFF
        buf = bytearray(head)
        if hdr > PAGE:
            self.f.seek(self.end * PAGE)
            buf += self.f.read(hdr - PAGE)
            buf += bytes(max(0, hdr - len(buf)))
        need = 0x18 + self.count * 2
        if len(buf) < need:
            raise ValueError('game.pak: table cut short')
        self.head = bytes(head)
        self.t = list(struct.unpack_from('<%dH' % self.count, buf, 0x18)) + [self.end & 0xFFFF]

    def __del__(self):
        try:
            self.f.close()
        except Exception:
            pass

    def page(self, i):
        seg = 0 if i < self.s1 else 1 if i < self.s2 else 2 if i < self.s3 else 3
        return self.t[i] + 0x10000 * seg

    def has(self, i):
        return 0 <= i < self.count and self.t[i] != 0xFFFF and self.t[i + 1] != 0xFFFF

    def size(self, i):
        return ((self.t[i + 1] - self.t[i]) & 0xFFFF) * PAGE if self.has(i) else 0

    def read(self, i, maxbytes=None):
        sz = self.size(i)
        if not sz:
            return None
        n = sz if maxbytes is None else min(sz, maxbytes)
        self.f.seek(self.page(i) * PAGE)
        d = self.f.read(n)
        return d if len(d) == n else None


class PakOut:
    """Writes a game.pak in the same layout: header page, the resources in id order padded to whole pages, then the
    rest of the table at endPage * 4096. Segments (the u16 page offsets wrap every 65536 pages) are chosen from the
    final layout, so a smaller file still addresses correctly."""

    def __init__(self, path, count, version):
        self.f = open(path, 'wb')
        self.count, self.version = count, version
        self.f.write(bytes(PAGE))
        self.page = 1
        self.starts = []                       # global start page per id, or None (no resource)

    def add(self, data):
        """Appends a resource; returns its start page. None (an id without a resource) is written as a zero-size
        resource: a 0xFFFF table entry would make the previous id unreadable (pak.cpp sizeBytes rejects an id whose
        successor is 0xFFFF), while a zero-size resource fails to read the same way for the id itself. An int is that
        many pages of zeros, written sparse, for tests of the segment logic."""
        if data is None:
            data = b''
        npages = data if isinstance(data, int) else pages(len(data))
        if npages >= 0x10000:
            raise ValueError('a resource of %d pages: the table stores sizes below 65536 pages' % npages)
        if self.page & 0xFFFF == 0xFFFF:       # an offset of 0xFFFF means "no resource" to the loader
            self.f.write(bytes(PAGE))
            self.page += 1
        self.starts.append(self.page)
        if isinstance(data, int):
            self.f.seek(self.f.tell() + data * PAGE)
            self.page += data
            return self.starts[-1]
        pad = (-len(data)) % PAGE
        self.f.write(data)
        if pad:
            self.f.write(bytes(pad))
        self.page += (len(data) + pad) // PAGE
        return self.starts[-1]

    def close(self):
        if self.page & 0xFFFF == 0xFFFF:
            self.f.write(bytes(PAGE))
            self.page += 1
        end = self.page
        if len(self.starts) != self.count:
            raise ValueError('resource count mismatch')
        if end > 4 * 0x10000:
            raise ValueError('game.pak needs %d pages: more than the 4 x 65536 its table can address '
                             '(use --png keep or a smaller --pak-budget-mb)' % end)
        seg_first = [None, None, None]         # first id of segment 1, 2, 3
        for i, p in enumerate(self.starts):
            for s in (1, 2, 3):
                if p >= s * 0x10000 and seg_first[s - 1] is None:
                    seg_first[s - 1] = i
        # a segment starts at the first id whose page lies in it
        s = [x if x is not None else 0xFFFFFFFF for x in seg_first]
        for a in (1, 2):                        # monotonic
            if s[a] < s[a - 1]:
                s[a] = s[a - 1]
        tab = []
        for i, p in enumerate(self.starts):
            seg = 0 if i < s[0] else 1 if i < s[1] else 2 if i < s[2] else 3
            off = p - 0x10000 * seg
            if not 0 <= off < 0xFFFF:
                raise ValueError('resource %d: page %d outside its segment' % (i, p))
            tab.append(off)
        tab.append(end & 0xFFFF)
        blob = struct.pack('<%dH' % (self.count + 1), *tab)
        head = bytearray(PAGE)
        struct.pack_into('<6I', head, 0, self.version, s[0], s[1], s[2], self.count, end)
        first = min(len(blob), PAGE - 0x18)
        head[0x18:0x18 + first] = blob[:first]
        self.f.seek(0)
        self.f.write(head)
        self.f.seek(end * PAGE)
        self.f.write(blob[first:])
        self.f.close()
        return end


# ------------------------------------------------------------------------------------------------ dxt.bin
def read_dxt_bin(path):
    """dxt.bin: u32 offset[0x2000] (0 = none), then per texture u16 w, h, format, 6 bytes, blocks (DXT5 w*h bytes,
    the others w*h/2)."""
    out = {}
    with open(path, 'rb') as f:
        data = f.read()
    if len(data) < 0x8000:
        raise ValueError('dxt.bin: short')
    offs = struct.unpack_from('<8192I', data, 0)
    for i, o in enumerate(offs):
        if not o or o + 12 > len(data):
            continue
        w, h, fmt = struct.unpack_from('<HHH', data, o)
        sz = w * h if fmt == 0x83F3 else w * h // 2
        if o + 12 + sz > len(data):
            continue
        out[i] = (w, h, fmt, data[o + 12:o + 12 + sz], data[o + 6:o + 12])
    return out


def write_dxt_bin(path, entries):
    """Entries: {id: (w, h, fmt, blocks, hdr6)}. An empty dict gives the 32 KB zero table."""
    table = [0] * 0x2000
    body = bytearray()
    for i in sorted(entries):
        w, h, fmt, blocks, hdr6 = entries[i]
        table[i] = 0x8000 + len(body)
        body += struct.pack('<HHH', w, h, fmt) + hdr6 + blocks
    with open(path, 'wb') as f:
        f.write(struct.pack('<8192I', *table))
        f.write(body)


# ------------------------------------------------------------------------------------------------ textures
class Tex:
    """What the converter knows about one texture id."""
    __slots__ = ('id', 'w', 'h', 'fmt', 'src', 'size', 'hdr67', 'world', 'ow', 'oh', 'ofmt', 'cls', 'new_w', 'new_h',
                 'convert', 'optional', 'done', 'note', 'over')

    def __init__(self, i, w, h, fmt, src, size, hdr67, cls):
        self.id, self.w, self.h, self.fmt, self.src, self.size, self.hdr67, self.cls = i, w, h, fmt, src, size, hdr67, cls
        self.ow, self.oh, self.ofmt = w, h, fmt
        self.new_w, self.new_h = w, h
        self.world = self.convert = self.optional = self.done = self.over = False
        self.note = ''


def classify(res):
    """Header of a game.pak resource -> (w, h, fmt, size, byte6, byte7), or None if it is not a texture. Same
    header as TextureLoader::load: {u16 w, u16 h, u16 format, u8, u8, u32 dataSize} then the data."""
    if res is None or len(res) < 12:
        return None
    w, h, fmt, b6, b7, size = struct.unpack_from('<HHHBBI', res, 0)
    if fmt not in ALL_FMTS or w == 0 or h == 0 or w > 4096 or h > 4096:
        return None
    avail = len(res) - 12
    if fmt == FMT_PNG:
        if res[12:20] != PNG_SIG or size > avail or size < 33:
            return None
        w, h = struct.unpack_from('>II', res, 12 + 16)     # IHDR; the loader uses the PNG's own size
        payload = size
    elif fmt in (FMT_4444, FMT_5551, FMT_565, FMT_LUMA):
        payload = w * h * 2
    elif fmt == FMT_LUM:
        payload = w * h
    elif fmt in DXT_FMTS:
        payload = size
    else:
        payload = w * h * (2 if fmt & 1 else 4) // 8
    if payload <= 0 or payload > avail or pages(12 + payload) != len(res) // PAGE or len(res) % PAGE:
        return None             # a texture resource is exactly the header and its data, padded to whole pages
    return w, h, fmt, size, b6, b7


def decode_resource(res, w, h, fmt, size):
    """game.pak texture resource -> RGBA8 (h, w, 4), or None when this tool does not convert the format."""
    body = res[12:]
    if fmt == FMT_PNG:
        from PIL import Image
        import io
        im = Image.open(io.BytesIO(body[:size]))
        if im.mode.startswith(('I', 'F')):                  # 16-bit grey: not a game texture, left alone
            return None
        im = im.convert('RGBA')
        return np.asarray(im, np.uint8).reshape(im.height, im.width, 4)
    if fmt == FMT_5551:
        return from5551(body, w, h)
    if fmt == FMT_4444:
        return from4444(body, w, h)
    if fmt == FMT_565:
        return from565(body, w, h)
    if fmt in DXT_FMTS:
        return decode_dxt(body[:size], w, h, fmt)
    if fmt in PVR_FMTS:
        return decode_pvrtc(body, w, h, bool(fmt & 1))
    return None


def build_resource(w, h, fmt, b6, b7, payload):
    return struct.pack('<HHHBBI', w, h, fmt, b6, b7, len(payload)) + payload


def convert_task(task):
    """Worker: one texture -> (new game.pak resource or None, note). A pure function of its input."""
    res, dxt, w, h, fmt, size, b6, b7, max_dim = task
    try:
        if dxt is not None:
            rgba = decode_dxt(dxt[3], dxt[0], dxt[1], dxt[2])
        else:
            rgba = decode_resource(res, w, h, fmt, size)
        if rgba is None:
            return None, 'format not converted'
        rgba = halve_to(rgba, max_dim)
        ofmt, payload = encode16(rgba)
        return build_resource(rgba.shape[1], rgba.shape[0], ofmt, b6, b7, payload), ''
    except Exception as e:                                  # a bad image keeps its original data
        return None, 'decode failed: %s: %s' % (type(e).__name__, e)


# ------------------------------------------------------------------------------------------------ the world set
def model_textures(b, off=0):
    """Texture ids of a cModel's draw records, only if Model::parse (port/src/gfx/model.cpp) would accept the model:
    'MG', u16 A, u8 B (not 0), u8 C, u16 D; D vertices of 16 bytes, B - 1 node blocks of 32 after the first block,
    C records of 12 {u16 texture, u16 vertexCount, u8 flags, u8 node, ...}, A animation blocks of 192; the model fits
    in the data, every record's node < B and the vertex counts add up to D exactly."""
    if len(b) < off + 0x30 or b[off:off + 2] != b'MG':
        return set()
    A, D = struct.unpack_from('<H', b, off + 2)[0], struct.unpack_from('<H', b, off + 6)[0]
    B, C = b[off + 4], b[off + 5]
    need = 16 + B * 32 + D * 16 + C * 12 + A * 192
    if B == 0 or off + need > len(b):
        return set()
    ro = off + 16 + B * 32 + D * 16
    ids, first = set(), 0
    for k in range(C):
        tex, count = struct.unpack_from('<HH', b, ro + 12 * k)
        first += count
        if first > D or b[ro + 12 * k + 5] >= B:
            return set()
        ids.add(tex)
    return ids if first == D else set()


def world_textures(pak):
    """Ids drawn only through models: every standalone cModel resource's batches and the models embedded in the world
    streaming blocks (the instances worldmap.cpp reads: sub-sector record fields 0x2A..0x30, instances of 16 bytes
    with the model offset at +8). The streaming block's own texture list (+0x32) is not read by the port, so it is
    not used here."""
    ids = set()
    for i in range(pak.count):
        head = pak.read(i, 8)
        if head and head[:2] == b'MG':
            ids |= model_textures(pak.read(i))
    wm = pak.read(1)
    if wm and len(wm) >= 8 + 42 * 0x76:
        blocks = set()
        for r in range(42):
            for c in range(59):
                v = struct.unpack_from('<H', wm, 8 + r * 0x76 + c * 2)[0]
                if v != 0xFFFF and pak.has(v):
                    blocks.add(v)
        for bid in sorted(blocks):
            b = pak.read(bid)
            if not b or len(b) < 0x40:
                continue
            for sub in range(4):
                so = struct.unpack_from('<H', b, 0x20 + sub * 2)[0]
                if so + 0x34 > len(b):
                    continue
                nI, n20a, nG = (struct.unpack_from('<H', b, so + o)[0] for o in (0x2A, 0x2C, 0x2E))
                i0 = so + 0x34 + nG * 16
                for k in range(nI):
                    io = i0 + k * 16
                    if io + 12 > len(b):
                        break
                    ids |= model_textures(b, struct.unpack_from('<I', b, io + 8)[0])
    return ids


def pixel_size_ids(pak):
    """Texture ids the game lays out by pixel size or reads through the resource directory (gGameDir, resource 0):
    never halved. Everything that names textures there, read as the port reads it:
      [7]  ped animation layers (pedsprites.cpp: u16 offset table at +2, 8-byte header, frames x layers x 12 bytes,
           the texture first in each layer), [9] effects sheet and [12] pickup sheet (u16 id first), [13] marker and
           targeting textures (u16 at +2 and +4), [10] font textures (u16 count, then ids), [22] HUD radar map
           (7 u16 header, three overview textures at 4..6, then columns x rows ids), [23] sprite-sheet slots,
           [26] backgrounds and PDA themes (plain u16 id tables). Over-inclusion only costs halving."""
    out = set()
    gd = pak.read(0)
    if not gd or len(gd) < 56:
        return out
    d = struct.unpack_from('<28H', gd, 0)

    def res(key):
        return pak.read(d[key]) if pak.has(d[key]) else None

    def u16(buf, o):
        return struct.unpack_from('<H', buf, o)[0] if buf and len(buf) >= o + 2 else None

    for key, offs in ((9, (0,)), (12, (0,)), (13, (2, 4))):
        r = res(key)
        for o in offs:
            v = u16(r, o)
            if v is not None:
                out.add(v)
    r = res(10)
    if r:
        for k in range(min(u16(r, 0) or 0, 64)):
            v = u16(r, 2 + 2 * k)
            if v is not None:
                out.add(v)
    r = res(22)
    if r and len(r) >= 14:
        hdr = struct.unpack_from('<7H', r, 0)
        out.update(hdr[4:7])
        n = min(hdr[2] * hdr[3], (len(r) - 14) // 2)
        out.update(struct.unpack_from('<%dH' % n, r, 14))
    for key in (23, 26):
        r = res(key)
        if r:
            out.update(struct.unpack_from('<%dH' % (len(r) // 2), r, 0))
    r = res(7)
    if r:
        for anim in range(0x226):
            off = u16(r, (anim + 1) * 2)
            if off is None or off * 4 + 8 > len(r):
                continue
            a = off * 4
            nf, nc = struct.unpack_from('<H', r, a)[0], r[a + 7]
            for k in range(nf * nc):
                v = u16(r, a + 8 + k * 12) if a + 8 + (k + 1) * 12 <= len(r) else None
                if v is not None:
                    out.add(v)
    out.discard(0xFFFF)
    return out


# ------------------------------------------------------------------------------------------------ driver
def mb(n):
    return '%.1f MB' % (n / 1e6)


def pages(nbytes):
    return -(-nbytes // PAGE)


def link_or_copy(src, dst):
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


def copy_tree(src, dst, skip):
    """Hard links (or copies) of every file of src in dst except the names in skip (relative paths)."""
    files = []
    for root, dirs, names in os.walk(src):
        rel = os.path.relpath(root, src)
        os.makedirs(os.path.join(dst, rel) if rel != '.' else dst, exist_ok=True)
        for n in names:
            r = os.path.normpath(os.path.join(rel, n))
            files.append(r)
            if r in skip:
                continue
            d = os.path.join(dst, r)
            if os.path.lexists(d):
                os.remove(d)
            link_or_copy(os.path.join(src, r), d)
    return files


def shrink_music(out_dir, rate, log):
    """The music at the root of OUT (hard links of DATA's files) as `rate` Hz mono MP3, each written to a new file
    that replaces the link (DATA is never written). A 2:1 (or k:1) rate cut with a box low-pass; other ratios by
    linear interpolation. Files already at or under `rate` mono are left as they are."""
    import soundfile as sf
    before = after = n = 0
    for name in sorted(os.listdir(out_dir)):
        path = os.path.join(out_dir, name)
        if not name.lower().endswith('.mp3') or not os.path.isfile(path):
            continue
        pcm, src = sf.read(path, dtype='float32', always_2d=True)
        if src <= rate and pcm.shape[1] == 1:
            continue
        mono = pcm.mean(axis=1)
        if src > rate:
            if src % rate == 0:
                k = src // rate
                mono = mono[:len(mono) // k * k].reshape(-1, k).mean(axis=1)
            else:
                t = np.arange(0, len(mono) - 1, src / rate)
                mono = np.interp(t, np.arange(len(mono)), mono).astype(np.float32)
        out_rate = min(src, rate)
        tmp = path + '.tmp'
        sf.write(tmp, mono, out_rate, format='MP3', subtype='MPEG_LAYER_III')
        before += os.path.getsize(path)
        os.replace(tmp, path)   # replaces the link, not the file it points to
        after += os.path.getsize(path)
        n += 1
    log('music: %d file(s) as %d Hz mono MP3, %s -> %s' % (n, rate, mb(before), mb(after)))


def class_of(fmt):
    return {FMT_PNG: 'PNG', FMT_5551: '5551', FMT_4444: '4444', FMT_565: '565', FMT_LUM: 'lum8', FMT_LUMA: 'lum+a8',
            **{f: 'DXT (pak)' for f in DXT_FMTS}, **{f: 'PVRTC' for f in PVR_FMTS}}[fmt]


def texture_inventory(pak, dxt):
    """{id: Tex} for every id the loader would turn into a texture (dxt.bin first, then game.pak)."""
    tex = {}
    for i in range(pak.count):
        info = classify(pak.read(i)) if pak.has(i) else None
        if info:
            tex[i] = Tex(i, info[0], info[1], info[2], 'pak', info[3], (info[4], info[5]), class_of(info[2]))
    for i, (dw, dh, dfmt, blocks, hdr6) in dxt.items():          # dxt.bin wins over game.pak
        old = tex.get(i)
        tex[i] = Tex(i, dw, dh, dfmt, 'dxt', len(blocks), (old.hdr67 if old else (hdr6[0], hdr6[1])), 'dxt.bin DXT')
    return tex


def plan(pak, tex, world, keep_size, args):
    """Decides per texture whether it is converted and to what size; PNG conversion is optional (budget)."""
    world_max = min(256, args.world_max) if args.halve_world else args.world_max
    for t in tex.values():
        t.world = t.id in world and t.id not in keep_size
        cap = min(R200_MAX, world_max) if t.world else R200_MAX
        t.new_w, t.new_h = halved_dims(t.w, t.h, cap)
        resized = (t.new_w, t.new_h) != (t.w, t.h)
        if max(t.w, t.h) > R200_MAX:
            t.over = True
        if t.id >= pak.count:
            t.convert, t.note = False, 'id beyond the game.pak table: stays in dxt.bin'
        elif t.fmt in (FMT_LUM, FMT_LUMA):                        # 8-bit formats are kept as they are
            t.convert, t.new_w, t.new_h = False, t.w, t.h
            if resized:
                t.note = 'luminance texture over its size cap kept'
        elif t.src == 'pak' and t.fmt in (FMT_565, FMT_4444):
            t.convert = resized                                   # already what minigl68k takes
        elif t.src == 'pak' and t.fmt == FMT_PNG:
            t.convert = resized or args.png != 'keep'
            t.optional = args.png == 'auto' and not resized
        else:
            t.convert = True                                      # DXT, PVRTC, 5551
    # game.pak size if every non-optional conversion is done and no optional one is
    total = 1
    for i in range(pak.count):
        if pak.has(i):
            total += pak.size(i) // PAGE
    for t in tex.values():
        if t.id >= pak.count:
            continue
        old = pak.size(t.id) // PAGE if pak.has(t.id) else 0
        new = pages(12 + t.new_w * t.new_h * 2) if t.convert and not t.optional else old
        total += new - old
    if args.png == 'auto':                                        # smallest first, until the budget is reached
        budget = int(args.pak_budget_mb * 1e6 / PAGE)
        opt = sorted((t for t in tex.values() if t.optional), key=lambda t: (t.new_w * t.new_h, t.id))
        for t in opt:
            old = pak.size(t.id) // PAGE
            add = pages(12 + t.new_w * t.new_h * 2) - old
            if total + add > budget:
                t.convert, t.note = False, 'PNG kept (pak budget %d MB)' % args.pak_budget_mb
            else:
                total += add
    return total


def convert(data_dir, out_dir, args, log):
    t0 = time.time()
    os.makedirs(out_dir, exist_ok=True)
    pak = PakIn(os.path.join(data_dir, 'game.pak'))
    dxt_path = os.path.join(data_dir, 'dxt.bin')
    dxt = read_dxt_bin(dxt_path) if os.path.exists(dxt_path) else {}
    tex = texture_inventory(pak, dxt)
    world = world_textures(pak)
    pix = pixel_size_ids(pak)
    keep = set(pix) | set(args.keep_size or [])
    if world & pix:
        log('warning: ids in model data that the game also lays out by pixel size, kept at full size: %s' %
            sorted(world & pix))
    expected = plan(pak, tex, world, keep, args)
    log('%d texture ids (%d from dxt.bin), %d in the world/model set, game.pak will be ~%s' % (
        len(tex), len(dxt), len(world & set(tex)), mb(expected * PAGE)))

    files = copy_tree(data_dir, out_dir, {'game.pak', 'dxt.bin'})
    if args.music_rate:
        shrink_music(out_dir, args.music_rate, log)
    count = pak.count
    outpak = PakOut(os.path.join(out_dir, 'game.pak'), count, pak.version)
    todo = [i for i in range(count) if i in tex and tex[i].convert]

    def make_task(i):
        t = tex[i]
        if t.src == 'dxt':
            return (None, dxt[i][:4], t.w, t.h, t.fmt, t.size, t.hdr67[0], t.hdr67[1], max(t.new_w, t.new_h))
        return (pak.read(i), None, t.w, t.h, t.fmt, t.size, t.hdr67[0], t.hdr67[1], max(t.new_w, t.new_h))

    pool = None
    jobs = args.jobs if args.jobs else max(1, (os.cpu_count() or 2) - 1)
    if jobs > 1:
        import multiprocessing as mp
        pool = mp.Pool(jobs)
    window, futures, nxt = 2 * jobs, {}, 0

    def fill():
        nonlocal nxt
        while pool and nxt < len(todo) and len(futures) < window:
            futures[todo[nxt]] = pool.apply_async(convert_task, (make_task(todo[nxt]),))
            nxt += 1

    def original(i):                     # the resource as it was; an absent or empty one becomes a zero-size resource
        return pak.read(i) or b''

    stats = Counter()
    for i in range(count):
        t = tex.get(i)
        if t is None or not t.convert:
            outpak.add(original(i))
            if t is not None:
                stats['copied: ' + t.cls] += 1
            continue
        fill()
        res = futures.pop(i).get() if pool else convert_task(make_task(i))
        new, note = res
        if new is None:
            t.convert, t.note, t.new_w, t.new_h = False, note, t.w, t.h
            outpak.add(original(i))
            stats['kept (%s): %s' % (note, t.cls)] += 1
            continue
        t.new_w, t.new_h, t.fmt = struct.unpack_from('<HHH', new, 0)
        t.done = True
        outpak.add(new)
        stats['%s -> %s' % (t.cls, '565' if t.fmt == FMT_565 else '4444')] += 1
    if pool:
        pool.close()
        pool.join()
    end_pages = outpak.close()

    remaining = {i: dxt[i] for i in dxt if not tex[i].done}
    write_dxt_bin(os.path.join(out_dir, 'dxt.bin'), remaining)
    write_manifest(out_dir, args, pak, tex, stats, remaining, files, end_pages, data_dir, time.time() - t0)
    log('wrote %s: game.pak %s (was %s) in %.0f s' % (out_dir, mb(os.path.getsize(os.path.join(out_dir, 'game.pak'))),
                                                       mb(os.path.getsize(os.path.join(data_dir, 'game.pak'))),
                                                       time.time() - t0))
    return tex


def root_pngs(data_dir):
    """PNG files of the data root (ss_*.png, fonts, legal screens): loaded by stb at run time, not converted."""
    try:
        from PIL import Image
    except ImportError:
        return []
    out = []
    for n in sorted(os.listdir(data_dir)):
        if n.lower().endswith('.png'):
            try:
                with Image.open(os.path.join(data_dir, n)) as im:
                    out.append((n, im.width, im.height))
            except Exception:
                pass
    return out


def write_manifest(out_dir, args, pak, tex, stats, remaining, files, end_pages, data_dir, seconds):
    L = []
    P = L.append
    world_max = min(256, args.world_max) if args.halve_world else args.world_max
    rewritten = ['game.pak', 'dxt.bin']
    P('amiga_manifest: prepare_amiga.py (world max %d texels, png %s)' % (world_max, args.png))
    P('')
    P('files rewritten: %s' % ', '.join(rewritten))
    P('files copied unchanged (hard links where possible): %d' % (len(files) - len(rewritten)))
    P('game.pak: %d ids, %d pages (%s), was %d pages (%s)' % (pak.count, end_pages, mb(end_pages * PAGE), pak.end,
                                                              mb(pak.end * PAGE)))
    P('dxt.bin: %d textures remain (was %d)' % (len(remaining), sum(1 for t in tex.values() if t.src == 'dxt')))
    P('')
    P('texture ids: %d (world/model set: %d, full size kept: %d)' % (
        len(tex), sum(1 for t in tex.values() if t.world), sum(1 for t in tex.values() if not t.world)))

    def vram(w, h, fmt=None):
        return w * h * (1 if fmt == FMT_LUM else 2)

    def pc(t):                                          # the PC's RGBA8 (luminance stays 8-bit there)
        return t.ow * t.oh * (1 if t.ofmt == FMT_LUM else 2 if t.ofmt == FMT_LUMA else 4)

    classes = defaultdict(lambda: [0, 0, 0, 0, 0])
    for t in tex.values():
        c = classes[t.cls]
        c[0] += 1
        c[1] += vram(t.ow, t.oh, t.ofmt)
        c[2] += vram(t.new_w, t.new_h, t.ofmt)
        c[3] += pc(t)
        c[4] += 1 if (t.new_w, t.new_h) != (t.ow, t.oh) else 0
    P('')
    P('%-14s %6s %12s %12s %12s %8s' % ('class (before)', 'ids', 'RGBA8 (PC)', '16-bit before', '16-bit after', 'resized'))
    tot = [0] * 5
    for k in sorted(classes):
        c = classes[k]
        P('%-14s %6d %12s %12s %12s %8d' % (k, c[0], mb(c[3]), mb(c[1]), mb(c[2]), c[4]))
        tot = [a + b for a, b in zip(tot, c)]
    P('%-14s %6d %12s %12s %12s %8d' % ('total', tot[0], mb(tot[3]), mb(tot[1]), mb(tot[2]), tot[4]))
    wset = [t for t in tex.values() if t.world]
    oset = [t for t in tex.values() if not t.world]
    P('')
    P('16-bit texel memory (VRAM; MiniGL also keeps a CPU copy), before -> after:')
    P('  world/model textures (%d ids): %s -> %s' % (len(wset), mb(sum(vram(t.ow, t.oh, t.ofmt) for t in wset)),
                                                     mb(sum(vram(t.new_w, t.new_h, t.ofmt) for t in wset))))
    P('  all other textures   (%d ids): %s -> %s (loaded on demand, never all at once)' % (
        len(oset), mb(sum(vram(t.ow, t.oh, t.ofmt) for t in oset)),
        mb(sum(vram(t.new_w, t.new_h, t.ofmt) for t in oset))))
    over = sorted(t.id for t in tex.values() if t.over)
    P('textures halved for the R200 limit (over %d texels): %s' % (R200_MAX, ('%d: %s' % (len(over), over[:40])) if over else 'none'))
    gaps = sum(1 for i in range(pak.count) if not pak.has(i))
    if gaps:
        P('ids without a readable resource in the input (written as zero-size resources): %d' % gaps)
    P('')
    P('conversions:')
    for k in sorted(stats):
        P('  %-60s %5d' % (k, stats[k]))
    P('')
    P('largest textures after conversion (id: size, was, class):')
    for t in sorted(tex.values(), key=lambda t: (-t.new_w * t.new_h, t.id))[:15]:
        P('  %5d: %dx%d  was %dx%d %s%s' % (t.id, t.new_w, t.new_h, t.ow, t.oh, t.cls, ' (world)' if t.world else ''))
    P('')
    P('world texture sizes after conversion: ' + ', '.join(
        '%dx%d x%d' % (w, h, n) for (w, h), n in sorted(Counter((t.new_w, t.new_h) for t in wset).items())))
    kept = [t for t in tex.values() if t.note]
    if kept:
        P('')
        P('textures left as they were, with the reason (%d):' % len(kept))
        for t in sorted(kept, key=lambda t: t.id)[:40]:
            P('  %5d: %dx%d %s: %s' % (t.id, t.w, t.h, t.cls, t.note))
        if len(kept) > 40:
            P('  ... %d more' % (len(kept) - 40))
    P('')
    rp = root_pngs(data_dir)
    if rp:
        P('PNG files in the data root (stb loads them as RGBA8 at run time, not converted): %d, %s as RGBA8' % (
            len(rp), mb(sum(w * h * 4 for _, w, h in rp))))
        for n, w, h in sorted(rp, key=lambda x: -x[1] * x[2])[:8]:
            P('  %s %dx%d' % (n, w, h))
        P('')
    P('rewritten files:')
    for n in rewritten:
        p = os.path.join(out_dir, n)
        h = hashlib.sha256()
        with open(p, 'rb') as f:
            for blk in iter(lambda: f.read(1 << 22), b''):
                h.update(blk)
        P('  %s %d bytes sha256 %s' % (n, os.path.getsize(p), h.hexdigest()))
    P('')
    P('time: %.0f s' % seconds)
    with open(os.path.join(out_dir, 'amiga_manifest.txt'), 'w') as f:
        f.write('\n'.join(L) + '\n')


# ------------------------------------------------------------------------------------------------ the loader, in Python
class LoaderIn:
    """TextureLoader::load's lookup: dxt.bin first, then the game.pak resource. Returns (source, w, h, format, payload)
    for the formats the loader handles, None otherwise."""

    def __init__(self, data_dir):
        self.pak = PakIn(os.path.join(data_dir, 'game.pak'))
        p = os.path.join(data_dir, 'dxt.bin')
        self.dxt = read_dxt_bin(p) if os.path.exists(p) else {}

    def load(self, i):
        if i in self.dxt:
            w, h, fmt, blocks, _ = self.dxt[i]
            return ('dxt.bin', w, h, fmt, blocks)
        if not self.pak.has(i):
            return None
        r = self.pak.read(i)
        if r is None or len(r) < 12:
            return None
        w, h, fmt = struct.unpack_from('<HHH', r, 0)
        size = struct.unpack_from('<I', r, 8)[0]
        if w == 0 or h == 0 or w > 4096 or h > 4096:
            return None
        avail = len(r) - 12
        px = r[12:]
        if fmt == FMT_PNG:
            if px[:8] != PNG_SIG:
                return None
            w, h = struct.unpack_from('>II', px, 16)
            return ('pak', w, h, fmt, px[:min(size, avail)])
        if fmt in (FMT_4444, FMT_5551, FMT_565, FMT_LUMA):
            return ('pak', w, h, fmt, px[:w * h * 2]) if avail >= w * h * 2 else None
        if fmt == FMT_LUM:
            return ('pak', w, h, fmt, px[:w * h]) if avail >= w * h else None
        if fmt in DXT_FMTS:
            return ('pak', w, h, fmt, px[:min(size, avail)])
        if fmt in PVR_FMTS:
            need = w * h * (2 if fmt & 1 else 4) // 8
            return ('pak', w, h, fmt, px[:need]) if avail >= need else None
        return None


def check(data_dir, out_dir, log):
    """Every resource a loader would open exists in OUT and decodes: the same file set; game.pak with the same ids;
    every readable non-texture resource of DATA equal in OUT (up to the zero padding page that keeps a start page
    from being 0xFFFF); every texture of DATA loads through the loader's lookup (dxt.bin, then game.pak) in a format
    minigl68k takes (565, 4444, 8-bit luminance, or PNG when kept), within the R200's 2048 limit, with its payload
    as long as its header says. A texture that is not a world/model one keeps its size (halved only to fit 2048);
    a world one never grows. dxt.bin ids beyond the game.pak table stay in dxt.bin on purpose."""
    bad = []
    for root, _, fs in os.walk(data_dir):
        for n in fs:
            r = os.path.relpath(os.path.join(root, n), data_dir)
            if not os.path.exists(os.path.join(out_dir, r)):
                bad.append('missing file ' + r)
    a, b = LoaderIn(data_dir), LoaderIn(out_dir)
    if a.pak.count != b.pak.count:
        bad.append('pak id count %d != %d' % (a.pak.count, b.pak.count))
    world = world_textures(a.pak) - pixel_size_ids(a.pak)
    n_tex = n_ok = 0
    for i in range(min(a.pak.count, b.pak.count)):
        ta = a.load(i)
        if ta is not None and (i in a.dxt or classify(a.pak.read(i)) is not None):
            n_tex += 1
            tb = b.load(i)
            if tb is None:
                bad.append('texture %d does not load from OUT' % i)
                continue
            _, w, h, fmt, payload = tb
            _, ow, oh, _, _ = ta
            if not (1 <= w <= R200_MAX and 1 <= h <= R200_MAX):
                bad.append('texture %d: %dx%d over the R200 limit' % (i, w, h))
            elif i in world and (w > ow or h > oh):
                bad.append('texture %d (world): %dx%d grew from %dx%d' % (i, w, h, ow, oh))
            elif i not in world and (w, h) != halved_dims(ow, oh, R200_MAX):
                bad.append('texture %d: %dx%d, not the size of its source %dx%d' % (i, w, h, ow, oh))
            elif fmt in (FMT_565, FMT_4444, FMT_LUMA) and len(payload) != w * h * 2:
                bad.append('texture %d: %dx%d format %04X payload %d bytes' % (i, w, h, fmt, len(payload)))
            elif fmt not in (FMT_565, FMT_4444, FMT_LUM, FMT_LUMA, FMT_PNG):
                bad.append('texture %d: format %04X is not a minigl68k source' % (i, fmt))
            else:
                n_ok += 1
        else:
            ra = a.pak.read(i)
            if ra:                                              # readable and not empty
                rb = b.pak.read(i)
                if rb is None or rb[:len(ra)] != ra or any(rb[len(ra):]):
                    bad.append('resource %d (not a texture) differs' % i)
    left = [i for i in b.dxt if i in a.dxt and i < a.pak.count]
    if left:
        bad.append('%d texture(s) left in dxt.bin: %s' % (len(left), left[:10]))
    log('check: %d texture ids in DATA, %d load from OUT in a 16-bit format; %d problem(s)' % (n_tex, n_ok, len(bad)))
    for x in bad[:30]:
        log('  ' + x)
    return not bad


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('data')
    ap.add_argument('out')
    ap.add_argument('--halve-world', action='store_true', help='world/model textures at most 256 (default 512)')
    ap.add_argument('--world-max', type=int, default=512, help='world/model textures at most this many texels')
    ap.add_argument('--png', choices=('auto', 'raw', 'keep'), default='auto')
    ap.add_argument('--pak-budget-mb', type=float, default=768.0, help='--png auto stops converting at this size')
    ap.add_argument('--keep-size', type=int, nargs='*', help='extra texture ids that are never halved')
    ap.add_argument('--jobs', type=int, default=0, help='worker processes (1 = none; default cpus - 1)')
    ap.add_argument('--music-rate', type=int, default=22050, help='music re-encoded at this rate, mono (0: kept)')
    ap.add_argument('--check', action='store_true', help='verify OUT after converting')
    ap.add_argument('--check-only', action='store_true', help='only verify an existing OUT')
    args = ap.parse_args(argv)

    def log(s):
        print(s, flush=True)

    if os.path.abspath(args.data) == os.path.abspath(args.out):
        log('DATA and OUT must differ')
        return 2
    if not args.check_only:
        convert(args.data, args.out, args, log)
    if args.check or args.check_only:
        return 0 if check(args.data, args.out, log) else 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
