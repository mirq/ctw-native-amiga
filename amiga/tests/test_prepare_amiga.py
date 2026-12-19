# SPDX-License-Identifier: GPL-3.0-only
# See LICENSE in the repository root.
"""Tests of amiga/tools/prepare_amiga.py on synthetic data only (no game data):

    python3 -I amiga/tests/test_prepare_amiga.py     (from the repository root; needs numpy and Pillow, g++ optional)

DXT1/3/5 block decoding to 565/4444, 5551 -> 4444, the PVRTC decoder against port/src/gfx/texload.cpp's DecodePVRTC
compiled on the host, the halving filter, a synthetic game.pak / dxt.bin through the writer and a Python copy of the
loader's lookup (dxt.bin first, then game.pak), and a whole conversion of a small data directory.
"""
import importlib.util
import io
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
from types import SimpleNamespace

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
_spec = importlib.util.spec_from_file_location('prepare_amiga', os.path.join(ROOT, 'amiga', 'tools', 'prepare_amiga.py'))
pa = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(pa)


def write_file(path, data):
    with open(path, 'wb') as f:
        f.write(data)


def read_file(path, mode='rb'):
    with open(path, mode) as f:
        return f.read()


def u16s(buf):
    return list(struct.unpack('<%dH' % (len(buf) // 2), buf))


def dxt1_block(c0, c1, indices):
    bits = 0
    for i, v in enumerate(indices):
        bits |= v << (2 * i)
    return struct.pack('<HHI', c0, c1, bits)


class DxtDecode(unittest.TestCase):
    def test_dxt1_four_colour_block_to_565(self):
        # red, blue, 2/3 red + 1/3 blue = (170, 0, 85), 1/3 red + 2/3 blue = (85, 0, 170); indices 0 1 2 3 per row
        blk = dxt1_block(0xF800, 0x001F, [0, 1, 2, 3] * 4)
        rgba = pa.decode_dxt(blk, 4, 4, 0x83F0)
        fmt, payload = pa.encode16(rgba)
        self.assertEqual(fmt, 0x8363)
        self.assertEqual(u16s(payload), [0xF800, 0x001F, 0xA80A, 0x5015] * 4)

    def test_dxt1_three_colour_block(self):
        # c0 < c1: index 2 = average, index 3 = black (opaque in the RGB format, transparent in the RGBA one)
        blk = dxt1_block(0x0000, 0xFFFF, [0, 1, 2, 3] * 4)
        fmt, payload = pa.encode16(pa.decode_dxt(blk, 4, 4, 0x83F0))
        self.assertEqual((fmt, u16s(payload)), (0x8363, [0x0000, 0xFFFF, 0x7BEF, 0x0000] * 4))
        rgba = pa.decode_dxt(blk, 4, 4, 0x83F1)
        fmt, payload = pa.encode16(rgba)
        self.assertEqual(fmt, 0x8033)
        self.assertEqual(u16s(payload), [0x000F, 0xFFFF, 0x777F, 0x0000] * 4)

    def test_dxt3_explicit_alpha_to_4444(self):
        alpha = bytes((2 * k) | ((2 * k + 1) << 4) for k in range(8))          # pixel i has alpha nibble i
        blk = alpha + dxt1_block(0xF800, 0x001F, [0, 1, 2, 3] * 4)
        fmt, payload = pa.encode16(pa.decode_dxt(blk, 4, 4, 0x83F2))
        self.assertEqual(fmt, 0x8033)
        colour = [0xF000, 0x00F0, 0xA050, 0x50A0] * 4
        self.assertEqual(u16s(payload), [c | i for i, c in enumerate(colour)])

    def test_dxt5_interpolated_alpha(self):
        def block(a0, a1, sel):
            bits = 0
            for i in range(16):
                bits |= (sel[i] & 7) << (3 * i)
            return bytes([a0, a1]) + bits.to_bytes(6, 'little') + dxt1_block(0xF800, 0xF800, [0] * 16)
        a4 = lambda a: (a * 15 + 127) // 255
        # a0 > a1: 8 values; a0 <= a1: 6 values plus 0 and 255
        fmt, payload = pa.encode16(pa.decode_dxt(block(255, 0, [i % 8 for i in range(16)]), 4, 4, 0x83F3))
        self.assertEqual([v & 15 for v in u16s(payload)[:8]], [15, 0, 13, 11, 9, 6, 4, 2])
        self.assertEqual([v & 15 for v in u16s(payload)[:8]], [a4(a) for a in (255, 0, 218, 182, 145, 109, 72, 36)])
        fmt, payload = pa.encode16(pa.decode_dxt(block(0, 255, [i % 8 for i in range(16)]), 4, 4, 0x83F3))
        self.assertEqual([v & 15 for v in u16s(payload)[:8]], [0, 15, 3, 6, 9, 12, 0, 15])
        self.assertTrue(all(v & 0xFFF0 == 0xF000 for v in u16s(payload)))

    def test_block_layout_of_a_larger_image(self):
        solid = lambda c: dxt1_block(c, c, [0] * 16)
        data = solid(0xF800) + solid(0x07E0) + solid(0x001F) + solid(0xFFFF)     # blocks left to right, top to bottom
        rgba = pa.decode_dxt(data, 8, 8, 0x83F0)
        self.assertEqual(tuple(rgba[0, 0, :3]), (255, 0, 0))
        self.assertEqual(tuple(rgba[3, 7, :3]), (0, 255, 0))
        self.assertEqual(tuple(rgba[7, 0, :3]), (0, 0, 255))
        self.assertEqual(tuple(rgba[4, 4, :3]), (255, 255, 255))

    def test_16_bit_round_trips(self):
        v = np.arange(65536, dtype='<u2')
        self.assertEqual(pa.quant565(pa.from565(v.tobytes(), 256, 256)), v.tobytes())
        self.assertEqual(pa.quant4444(pa.from4444(v.tobytes(), 256, 256)), v.tobytes())


class FiveFiveFiveOne(unittest.TestCase):
    def resource(self, texels):
        body = struct.pack('<%dH' % len(texels), *texels)
        return pa.build_resource(2, 2, 0x8034, 0, 0, body)

    def test_5551_with_alpha_to_4444(self):
        res = self.resource([0xF83F, 0x0000, 0x0001, 0x07C1])
        out, note = pa.convert_task((res, None, 2, 2, 0x8034, 8, 0, 0, 2048))
        self.assertEqual(note, '')
        w, h, fmt, _, _, size = struct.unpack_from('<HHHBBI', out, 0)
        self.assertEqual((w, h, fmt, size), (2, 2, 0x8033, 8))
        self.assertEqual(u16s(out[12:]), [0xF0FF, 0x0000, 0x000F, 0x0F0F])

    def test_opaque_5551_to_565(self):
        res = self.resource([0xF83F, 0x0001, 0x0001, 0x07C1])
        out, _ = pa.convert_task((res, None, 2, 2, 0x8034, 8, 0, 0, 2048))
        self.assertEqual(struct.unpack_from('<H', out, 4)[0], 0x8363)
        self.assertEqual(u16s(out[12:]), [0xF81F, 0x0000, 0x0000, 0x07E0])


def reference_decoder():
    """DecodePVRTC from port/src/gfx/texload.cpp, compiled on the host (None without g++)."""
    if shutil.which('g++') is None:
        return None
    src = read_file(os.path.join(ROOT, 'port', 'src', 'gfx', 'texload.cpp'), 'r')
    a = src.index('static uint32_t twiddle')
    b = src.index('// ------------------------------------------------------------------ loader')
    code = ('#include <cstdint>\n#include <cstdio>\n#include <cstdlib>\n#include <vector>\n#include <algorithm>\n'
            '#include <cmath>\n#include "os/le.h"\n' + src[a:b] + '''
int main(int argc, char** argv) {
    int w = atoi(argv[1]), h = atoi(argv[2]);
    bool two = atoi(argv[3]) != 0;
    std::vector<uint8_t> in((size_t)w * h);
    FILE* f = fopen(argv[4], "rb");
    size_t n = fread(in.data(), 1, in.size(), f);
    fclose(f);
    (void)n;
    std::vector<uint8_t> out((size_t)w * h * 4);
    DecodePVRTC(in.data(), w, h, two, out.data());
    f = fopen(argv[5], "wb");
    fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    return 0;
}
''')
    d = tempfile.mkdtemp(prefix='pvr_ref_')
    cpp, exe = os.path.join(d, 'ref.cpp'), os.path.join(d, 'ref')
    write_file(cpp, code.encode())
    r = subprocess.run(['g++', '-std=gnu++17', '-O2', '-I', os.path.join(ROOT, 'port', 'src'), cpp, '-o', exe],
                       capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError(r.stderr)
    return d, exe


class Pvrtc(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ref = reference_decoder()

    @classmethod
    def tearDownClass(cls):
        if cls.ref:
            shutil.rmtree(cls.ref[0], ignore_errors=True)

    def compare(self, w, h, two, seed):
        if not self.ref:
            self.skipTest('no g++')
        rng = np.random.RandomState(seed)
        n = max(1, w // (8 if two else 4)) * max(1, h // 4) * 8
        data = rng.randint(0, 256, n).astype(np.uint8).tobytes()
        d, exe = self.ref
        fin, fout = os.path.join(d, 'in.bin'), os.path.join(d, 'out.bin')
        write_file(fin, data)
        subprocess.run([exe, str(w), str(h), '1' if two else '0', fin, fout], check=True)
        want = np.frombuffer(read_file(fout), np.uint8).reshape(h, w, 4)
        got = pa.decode_pvrtc(data, w, h, two)
        self.assertEqual(got.shape, want.shape)
        self.assertTrue((got == want).all(), 'differs at %d texels' % int((got != want).any(axis=2).sum()))

    def test_4bpp_square(self):
        self.compare(32, 32, False, 1)

    def test_4bpp_rectangle(self):
        self.compare(64, 16, False, 2)
        self.compare(16, 64, False, 3)

    def test_2bpp_square(self):
        self.compare(32, 32, True, 4)

    def test_2bpp_rectangle(self):
        self.compare(64, 16, True, 5)
        self.compare(16, 32, True, 6)

    def test_4bpp_many_seeds(self):
        for s in range(10, 16):
            self.compare(16, 16, False, s)
            self.compare(32, 16, True, s)


class Halving(unittest.TestCase):
    def test_box_filter(self):
        img = np.zeros((4, 4, 4), np.uint8)
        img[..., 3] = 255
        img[:2, :2, :3] = [10, 20, 30]
        img[:2, :2][0, 0, :3] = [11, 21, 31]            # (11 + 3 * 10 + 2) >> 2 = 10
        img[2:, 2:, :3] = [255, 255, 255]
        out = pa.halve(img)
        self.assertEqual(out.shape, (2, 2, 4))
        self.assertEqual(tuple(out[0, 0]), (10, 20, 30, 255))
        self.assertEqual(tuple(out[1, 1]), (255, 255, 255, 255))
        self.assertEqual(tuple(out[0, 1]), (0, 0, 0, 255))

    def test_transparent_texels_do_not_bleed(self):
        img = np.zeros((2, 2, 4), np.uint8)
        img[0, 0] = [255, 0, 0, 255]
        out = pa.halve(img)                              # three transparent black texels around one red one
        self.assertEqual(tuple(out[0, 0]), (255, 0, 0, 64))

    def test_halve_to_and_dims(self):
        img = np.full((1024, 512, 4), 7, np.uint8)
        self.assertEqual(pa.halve_to(img, 256).shape, (256, 128, 4))
        self.assertEqual(pa.halved_dims(1024, 512, 256), (256, 128))
        self.assertEqual(pa.halved_dims(4096, 2048, 2048), (2048, 1024))
        self.assertEqual(pa.halved_dims(100, 50, 2048), (100, 50))
        self.assertEqual(pa.halved_dims(5, 3, 2), (2, 1))
        self.assertEqual(pa.halve_to(np.zeros((5, 3, 4), np.uint8), 2).shape, (2, 1, 4))


def png_bytes(w, h, mode, fill):
    from PIL import Image
    im = Image.new(mode, (w, h), fill)
    b = io.BytesIO()
    im.save(b, 'PNG')
    return b.getvalue()


def texture_resource(w, h, fmt, payload):
    return pa.build_resource(w, h, fmt, 0, 0, payload)


def write_pak(path, resources, version=1):
    """resources: list of bytes / None / int (that many empty pages) through the converter's own writer."""
    out = pa.PakOut(path, len(resources), version)
    for r in resources:
        out.add(r)
    return out.close()


class WorldSetAndPixelUsers(unittest.TestCase):
    def model(self, A=0, B=1, C=None, D=0, counts=((7, 0),), node=0):
        C = len(counts) if C is None else C
        b = b'MG' + struct.pack('<H', A) + bytes([B, C]) + struct.pack('<H', D) + bytes(8) + bytes(32 * B + 16 * D)
        for tex, n in counts:
            b += struct.pack('<HHBBBBI', tex, n, 0, node, 0, 0, 1)
        return b + bytes(192 * A + 64)

    def test_model_must_pass_model_parse(self):
        self.assertEqual(pa.model_textures(self.model()), {7})
        self.assertEqual(pa.model_textures(self.model(B=0)), set())                      # B == 0
        self.assertEqual(pa.model_textures(self.model(D=3)), set())                      # counts do not add up to D
        self.assertEqual(pa.model_textures(self.model(D=3, counts=((7, 2), (8, 1)))), {7, 8})
        self.assertEqual(pa.model_textures(self.model(D=3, counts=((7, 2), (8, 2)))), set())   # over D
        self.assertEqual(pa.model_textures(self.model(node=1)), set())                   # node >= B
        self.assertEqual(pa.model_textures(self.model()[:55]), set())                    # cut short

    def test_pixel_size_users_of_the_directory(self):
        d = tempfile.mkdtemp(prefix='prep_pix_')
        self.addCleanup(shutil.rmtree, d, True)
        gd = [0xFFFF] * 28
        tables = {}
        tables[1] = b'\xff' * 8192
        gd[7], gd[10], gd[22], gd[23], gd[26], gd[13], gd[12] = 2, 3, 4, 5, 6, 7, 8
        # ped animations: offset table at +2, anim 0 at offset 10 (x4 = 40): 1 frame, 2 layers, nc at byte 7
        anim = bytearray(40)
        struct.pack_into('<H', anim, 2, 10)
        hdr = bytearray(8)
        struct.pack_into('<H', hdr, 0, 1)                       # frames
        hdr[7] = 2                                              # layers
        anim += hdr + struct.pack('<H', 301) + bytes(10) + struct.pack('<H', 302) + bytes(10)
        fonts = struct.pack('<HHH', 2, 401, 402)
        radar = struct.pack('<7H', 0, 0, 2, 1, 501, 502, 503) + struct.pack('<2H', 601, 602)
        slots = struct.pack('<3H', 0, 701, 702)
        bgs = struct.pack('<3H', 0, 801, 802)
        marker = struct.pack('<3H', 0, 901, 902)
        pick = struct.pack('<H', 1001)
        res = [struct.pack('<28H', *gd), tables[1], bytes(anim), fonts, radar, slots, bgs, marker, pick]
        # resource ids: 2 anims, 3 fonts, 4 radar, 5 slots, 6 backgrounds, 7 marker, 8 pickups
        path = os.path.join(d, 'game.pak')
        write_pak(path, res)
        got = pa.pixel_size_ids(pa.PakIn(path))
        self.assertTrue({301, 302, 401, 402, 501, 502, 503, 601, 602, 701, 702, 801, 802, 901, 902, 1001} <= got, sorted(got))

    def test_classify_requires_the_exact_page_count(self):
        res = texture_resource(2, 2, 0x8363, bytes(8))
        res += bytes(4096 - len(res))
        self.assertIsNotNone(pa.classify(res))
        self.assertIsNone(pa.classify(res + bytes(4096)))                                  # one page too many
        self.assertIsNone(pa.classify(res[:-1]))                                           # not whole pages


class PakRoundTrip(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix='prep_test_')
        self.addCleanup(shutil.rmtree, self.dir, True)

    def test_pak_writer_and_reader_agree(self):
        res = [b'directory' + bytes(100), bytes(range(256)) * 40, b'x' * 4096, b'y' * 4097]
        end = write_pak(os.path.join(self.dir, 'game.pak'), res)
        pak = pa.PakIn(os.path.join(self.dir, 'game.pak'))
        self.assertEqual((pak.count, pak.end), (4, end))
        for i, r in enumerate(res):
            got = pak.read(i)
            self.assertEqual(got[:len(r)], r)
            self.assertEqual(len(got) % pa.PAGE, 0)
        self.assertEqual(pak.size(2), 4096)
        self.assertEqual(pak.size(3), 8192)

    def test_header_matches_the_loaders_layout(self):
        # pak.cpp: page 0 holds u32 version, seg1..3, count, endPage and the u16 table at 0x18; the table goes on at
        # endPage * 4096 for count > 2036; the table has a final entry (the end page)
        res = [bytes([i % 251]) * (1 + i) for i in range(3000)]
        end = write_pak(os.path.join(self.dir, 'game.pak'), res)
        raw = read_file(os.path.join(self.dir, 'game.pak'))
        v = struct.unpack_from('<6I', raw, 0)
        self.assertEqual((v[0], v[4], v[5]), (1, 3000, end))
        self.assertEqual(len(raw), end * 4096 + (3001 * 2 + 0x18 - 0x1000))
        self.assertEqual(struct.unpack_from('<H', raw, 0x18)[0], 1)             # resource 0 on page 1
        pak = pa.PakIn(os.path.join(self.dir, 'game.pak'))
        for i in (0, 1, 2035, 2036, 2037, 2999):
            self.assertEqual(pak.read(i)[:len(res[i])], res[i])

    def test_segments_when_the_pak_is_larger_than_256_mb(self):
        # two resources of 40000 pages (sparse zeros; a resource is below 65536 pages): ids 3 and 4 lie in segment 1
        path = os.path.join(self.dir, 'game.pak')
        out = pa.PakOut(path, 5, 1)
        out.add(b'first')
        out.add(40000)
        out.add(40000)
        out.add(b'fourth')
        out.add(b'fifth')
        end = out.close()
        pak = pa.PakIn(path)
        self.assertEqual(end, 1 + 1 + 80000 + 1 + 1)
        self.assertEqual((pak.s1, pak.s2, pak.s3), (3, 0xFFFFFFFF, 0xFFFFFFFF))   # id 3 starts at page 80002 >= 65536
        self.assertEqual(pak.read(3)[:6], b'fourth')
        self.assertEqual(pak.read(4)[:5], b'fifth')
        self.assertEqual(pak.size(1), 40000 * 4096)
        self.assertEqual(pak.page(3), 80002)

    def test_no_resource_has_page_offset_ffff(self):
        # the loader reads 0xFFFF as "no resource": a resource starting at page 65535 is moved one page on
        path = os.path.join(self.dir, 'game.pak')
        out = pa.PakOut(path, 3, 1)
        out.add(b'a')
        out.add(65533)                                    # pages 2 .. 65534
        out.add(b'c')
        out.close()
        pak = pa.PakIn(path)
        self.assertNotIn(0xFFFF, pak.t[:3])
        self.assertEqual(pak.read(2)[:1], b'c')

    def test_dxt_bin_round_trip_and_python_loader_lookup(self):
        blocks = dxt1_block(0xF800, 0x001F, [0] * 16)
        path = os.path.join(self.dir, 'dxt.bin')
        pa.write_dxt_bin(path, {5: (4, 4, 0x83F0, blocks, b'\0' * 6)})
        got = pa.read_dxt_bin(path)
        self.assertEqual(got[5][:4], (4, 4, 0x83F0, blocks))
        pa.write_dxt_bin(path, {})
        self.assertEqual(os.path.getsize(path), 0x8000)
        self.assertEqual(pa.read_dxt_bin(path), {})
        # dxt.bin wins over game.pak, as TextureLoader::load
        pa.write_dxt_bin(path, {1: (4, 4, 0x83F0, blocks, b'\0' * 6)})
        write_pak(os.path.join(self.dir, 'game.pak'),
                  [bytes(100), texture_resource(2, 2, 0x8363, bytes(8)), texture_resource(2, 2, 0x8363, bytes(8))])
        loader = pa.LoaderIn(self.dir)
        self.assertEqual(loader.load(1)[:4], ('dxt.bin', 4, 4, 0x83F0))
        self.assertEqual(loader.load(2)[:4], ('pak', 2, 2, 0x8363))
        self.assertIsNone(loader.load(0))


class WholeConversion(unittest.TestCase):
    """A small data directory: world model textures are halved, sprite-sheet textures are not."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix='prep_conv_')
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.data, self.out = os.path.join(self.dir, 'data'), os.path.join(self.dir, 'out')
        os.makedirs(self.data)
        rng = np.random.RandomState(7)
        gd = struct.pack('<28H', *([0xFFFF] * 28))
        gd = bytearray(gd)
        struct.pack_into('<H', gd, 9 * 2, 12)                           # gGameDir[9]: the effects sheet resource
        # model: header 16, 1 node block of 32 (B=1 means B*32 bytes), 0 vertices, 1 batch of 12: texture 10
        model = bytearray(b'MG' + struct.pack('<H', 0) + bytes([1, 2]) + struct.pack('<H', 0) + bytes(8))
        model += bytes(32) + struct.pack('<HHBBBBI', 10, 0, 0, 0, 0, 0, 1) + struct.pack('<HHBBBBI', 11, 0, 0, 0, 0, 0, 1)
        dxt_blocks = b''.join(dxt1_block(0xF800 + k, 0x001F, [k % 4] * 16) for k in range(64))      # 32x32
        pvr = rng.randint(0, 256, 8 * (16 // 4) * (16 // 4)).astype(np.uint8).tobytes()   # 16x16 4bpp
        self.pak = [
            bytes(gd),                                                                           # 0 directory
            b'\xff' * 8192,                                                                      # 1 world map: no blocks
            b'',                                                                                 # 2: a PNG, below
            texture_resource(2, 2, 0x8034, struct.pack('<4H', 0xF83F, 0, 1, 0x07C1)),            # 3: 5551 with alpha
            texture_resource(16, 16, 0x8C00, pvr),                                               # 4: PVRTC
            texture_resource(4, 2, 0x8363, struct.pack('<8H', *range(8))),                       # 5: 565 stays as it is
            b'not a texture' + bytes(50),                                                        # 6
            texture_resource(16, 16, 0x8C00, pvr),                                               # 7: overridden by dxt.bin
            bytes(model),                                                                        # 8: a model using texture 10
            b'',                                                                                 # 9: empty resource
            texture_resource(128, 128, 0x8363, bytes(128 * 128 * 2)),                            # 10: world texture
            texture_resource(128, 128, 0x8363, bytes(128 * 128 * 2)),                            # 11: also a world texture...
            struct.pack('<HH', 11, 0) + bytes(26 * 8) + bytes(100),                              # 12: ...but the effects sheet
            texture_resource(4, 4, 0x1909, bytes(16)),                                           # 13: luminance
        ]
        # texture 2 as a real PNG resource
        png = png_bytes(8, 8, 'RGBA', (0, 255, 0, 128))
        self.pak[2] = struct.pack('<HHHBBI', 8, 8, 0xBEEF, 0, 0, len(png)) + png
        # the model: texture 10 is a world texture; the effects sheet 11 is read by pixel size: both are 128 x 128
        write_pak(os.path.join(self.data, 'game.pak'), self.pak)
        pa.write_dxt_bin(os.path.join(self.data, 'dxt.bin'), {7: (32, 32, 0x83F0, dxt_blocks, b'\0' * 6)})
        write_file(os.path.join(self.data, 'other.bin'), b'unchanged')
        os.makedirs(os.path.join(self.data, 'sub'))
        write_file(os.path.join(self.data, 'sub', 'x.txt'), b'x')
        self.args = SimpleNamespace(halve_world=False, world_max=64, png='raw', pak_budget_mb=768, keep_size=None, jobs=1,
                                    check=False, check_only=False)

    def run_convert(self, **kw):
        for k, v in kw.items():
            setattr(self.args, k, v)
        msgs = []
        pa.convert(self.data, self.out, self.args, msgs.append)
        return msgs

    def test_conversion(self):
        world = pa.world_textures(pa.PakIn(os.path.join(self.data, 'game.pak')))
        self.assertIn(10, world)
        self.assertIn(11, world)                                                  # ...and 11 is the effects sheet:
        self.assertEqual(pa.pixel_size_ids(pa.PakIn(os.path.join(self.data, 'game.pak'))), {11})
        self.run_convert()
        ld = pa.LoaderIn(self.out)
        self.assertEqual(ld.dxt, {})                                              # nothing left in dxt.bin
        self.assertEqual(ld.load(7)[:4], ('pak', 32, 32, 0x8363))                 # dxt.bin texture now in game.pak
        self.assertEqual(len(ld.load(7)[4]), 32 * 32 * 2)
        want = pa.quant565(pa.decode_dxt(pa.read_dxt_bin(os.path.join(self.data, 'dxt.bin'))[7][3], 32, 32, 0x83F0))
        self.assertEqual(ld.load(7)[4], want)
        self.assertEqual(ld.load(2)[:4], ('pak', 8, 8, 0x8033))                   # PNG with alpha -> raw 4444
        self.assertEqual(u16s(ld.load(2)[4])[0], 0x0F08)                          # (0, 255, 0, 128): a = (128*15+127)//255 = 8
        self.assertEqual(ld.load(3)[:4], ('pak', 2, 2, 0x8033))
        self.assertEqual(u16s(ld.load(3)[4]), [0xF0FF, 0x0000, 0x000F, 0x0F0F])
        wfmt, want = pa.encode16(pa.decode_pvrtc(self.pak[4][12:], 16, 16, False))   # PVRTC -> 565 / 4444
        self.assertEqual(ld.load(4)[:4], ('pak', 16, 16, wfmt))
        self.assertEqual(ld.load(4)[4], want)
        self.assertEqual(ld.load(5)[:4], ('pak', 4, 2, 0x8363))                   # 565 untouched
        self.assertEqual(u16s(ld.load(5)[4]), list(range(8)))
        self.assertEqual(ld.load(10)[:4], ('pak', 64, 64, 0x8363))                # world texture halved to the cap
        self.assertEqual(ld.load(11)[:4], ('pak', 128, 128, 0x8363))              # pixel-size user kept
        self.assertEqual(ld.load(13)[:4], ('pak', 4, 4, 0x1909))                  # luminance copied
        self.assertIsNone(ld.load(9))                                             # empty resource: nothing to load
        a, b = pa.PakIn(os.path.join(self.data, 'game.pak')), pa.PakIn(os.path.join(self.out, 'game.pak'))
        self.assertEqual(b.read(6)[:13], b'not a texture')
        self.assertEqual(b.read(0), a.read(0))
        self.assertEqual(b.read(8), a.read(8))
        self.assertEqual(read_file(os.path.join(self.out, 'other.bin')), b'unchanged')
        self.assertTrue(os.path.exists(os.path.join(self.out, 'sub', 'x.txt')))
        manifest = read_file(os.path.join(self.out, 'amiga_manifest.txt'), 'r')
        self.assertIn('files rewritten: game.pak, dxt.bin', manifest)
        self.assertIn('texture ids: 8', manifest)
        self.assertTrue(pa.check(self.data, self.out, lambda s: None))

    def test_halve_world_cap_and_png_keep(self):
        self.run_convert(world_max=32, png='keep')
        ld = pa.LoaderIn(self.out)
        self.assertEqual(ld.load(10)[:3], ('pak', 32, 32))
        self.assertEqual(ld.load(2)[:4], ('pak', 8, 8, 0xBEEF))                   # PNG kept
        self.assertTrue(pa.check(self.data, self.out, lambda s: None))

    def test_png_budget_converts_smallest_first(self):
        self.run_convert(png='auto', pak_budget_mb=0.001)
        self.assertEqual(pa.LoaderIn(self.out).load(2)[3], 0xBEEF)
        self.assertIn('PNG kept (pak budget', read_file(os.path.join(self.out, 'amiga_manifest.txt'), 'r'))

    def test_check_reports_damage(self):
        self.run_convert()
        os.remove(os.path.join(self.out, 'other.bin'))
        self.assertFalse(pa.check(self.data, self.out, lambda s: None))

    def test_every_id_stays_readable_with_gaps(self):
        # input: id 3 empty, id 4 absent (0xFFFF: id 3 is unreadable in the input), id 5 a texture
        for with_dxt in (False, True):
            d = os.path.join(self.dir, 'gap%d' % with_dxt)
            data, out = os.path.join(d, 'data'), os.path.join(d, 'out')
            os.makedirs(data)
            res = [bytes(100), b'\xff' * 8192, texture_resource(2, 2, 0x8363, bytes(8)), b'', b'',
                   texture_resource(2, 2, 0x8363, struct.pack('<4H', 1, 2, 3, 4))]
            path = os.path.join(data, 'game.pak')
            write_pak(path, res)
            raw = bytearray(read_file(path))
            struct.pack_into('<H', raw, 0x18 + 4 * 2, 0xFFFF)                    # id 4 absent
            write_file(path, bytes(raw))
            pa.write_dxt_bin(os.path.join(data, 'dxt.bin'),
                             {4: (4, 4, 0x83F0, dxt1_block(0xF800, 0x001F, [0] * 16), b'\0' * 6)} if with_dxt else {})
            self.assertFalse(pa.PakIn(path).has(3))
            self.assertTrue(pa.PakIn(path).has(5))
            args = SimpleNamespace(halve_world=False, world_max=512, png='raw', pak_budget_mb=768, keep_size=None, jobs=1)
            pa.convert(data, out, args, lambda m: None)
            o = pa.PakIn(os.path.join(out, 'game.pak'))
            self.assertTrue(all(o.has(i) for i in range(len(res))))              # no 0xFFFF: every id readable
            self.assertNotIn(0xFFFF, o.t[:len(res)])
            ld = pa.LoaderIn(out)
            self.assertEqual(u16s(ld.load(5)[4]), [1, 2, 3, 4])
            self.assertEqual(ld.load(4) is not None, with_dxt)
            if with_dxt:
                self.assertEqual(ld.load(4)[:4], ('pak', 4, 4, 0x8363))
            self.assertTrue(pa.check(data, out, lambda m: None))

    def test_pak_writer_refuses_a_resource_of_65536_pages(self):
        out = pa.PakOut(os.path.join(self.dir, 'big.pak'), 1, 1)
        with self.assertRaises(ValueError):
            out.add(65536)

    def test_absent_id_is_a_zero_size_resource(self):
        path = os.path.join(self.dir, 'z.pak')
        out = pa.PakOut(path, 3, 1)
        out.add(b'a')
        out.add(None)
        out.add(b'c')
        out.close()
        pak = pa.PakIn(path)
        self.assertTrue(pak.has(0) and pak.has(1) and pak.has(2))
        self.assertIsNone(pak.read(1))
        self.assertEqual(pak.read(2)[:1], b'c')

    def test_texture_over_2048_is_halved(self):
        self.assertEqual(pa.halved_dims(4096, 4096, pa.R200_MAX), (2048, 2048))
        self.assertEqual(pa.halved_dims(2048, 1024, pa.R200_MAX), (2048, 1024))


if __name__ == '__main__':
    unittest.main()
