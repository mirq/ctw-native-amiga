#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# See LICENSE in the repository root.
"""Turn the real machine's T:ctw.samples (src/amiga_sampler.cpp, CTW_SAMPLE=1) into a profile.

  samples.py ctw.samples GTACTW minigl68k.library [--game-map M] [--mgl-map M] [--from S] [--to S] [--top N]

Both binaries must be the very builds that ran (their symbols place the PCs). --from/--to pick a window in seconds
since Host_Init (one sample every 2 ms; the file holds CTW_SAMPLE_FROM..TO). Prints: the functions the PC was in (self), and for samples outside the
game's code (minigl68k, the ROM) or waiting, the game function that called down there (the first return address
into the game's code on the stack)."""
import argparse
import bisect
import collections
import os
import re
import struct
import subprocess

NM = os.path.expanduser("~/amiga/toolchains/m68k-amigaos-gcc-16.2-rc28/bin/m68k-amigaos-nm")
CXXFILT = os.path.expanduser("~/amiga/toolchains/m68k-amigaos-gcc-16.2-rc28/bin/m68k-amigaos-c++filt")


def symbols(path):
    out = subprocess.run([NM, "-n", path], capture_output=True, text=True, check=True).stdout
    addrs, names = [], []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "tT":
            addrs.append(int(parts[0], 16))
            names.append(parts[2])
    demangled = subprocess.run([CXXFILT], input="\n".join(n[1:] if n.startswith("_") else n for n in names),
                               capture_output=True, text=True).stdout.splitlines()
    return addrs, [d[:110] for d in demangled]


def add_locals(table, map_path):
    """The hunk linker drops local symbols (static functions): place each object's own from its .o, by the map."""
    lines = open(map_path).read().splitlines()
    places = []   # (address, object, archive member or None)
    for i, line in enumerate(lines):
        m = re.match(r"^ \.text\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S+)$", line)
        if not m or int(m.group(2), 16) == 0:
            continue
        obj = m.group(3)
        am = re.match(r"^(.*)\((.*)\)$", obj)
        places.append((int(m.group(1), 16), am.group(1) if am else obj, am.group(2) if am else None))
    found = {}
    for addr, path, member in places:
        # (paths are relative to where the link ran: the map's folder or one of its parents)
        here = os.path.dirname(os.path.abspath(map_path))
        full = path
        for _ in range(4):
            if os.path.isabs(path) or os.path.exists(os.path.join(here, path)):
                full = path if os.path.isabs(path) else os.path.join(here, path)
                break
            here = os.path.dirname(here)
        if not os.path.exists(full):
            continue
        out = subprocess.run([NM, full], capture_output=True, text=True).stdout
        current = None
        for line in out.splitlines():
            if line.endswith(":"):
                current = line[:-1]
                continue
            parts = line.split()
            if len(parts) == 3 and parts[1] == "t" and (member is None or current == member) \
                    and not parts[2].startswith(("_C.", "_CSWTCH", "__EH_FRAME", ".L")):
                found[addr + int(parts[0], 16)] = parts[2]
    names = [n[1:] if n.startswith("_") else n for n in found.values()]
    demangled = subprocess.run([CXXFILT], input="\n".join(names), capture_output=True, text=True).stdout.splitlines()
    merged = dict(zip(table[0], table[1]))
    for (addr, _), d in zip(found.items(), demangled):
        merged.setdefault(addr, d[:110])
    keys = sorted(merged)
    return keys, [merged[k] for k in keys]


def lookup(table, off):
    addrs, names = table
    i = bisect.bisect_right(addrs, off) - 1
    return names[i] if i >= 0 else "?"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("samples")
    ap.add_argument("game")
    ap.add_argument("minigl")
    ap.add_argument("--from", dest="t0", type=float, default=0)
    ap.add_argument("--to", dest="t1", type=float, default=1e9)
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--game-map", help="the link map of the game (ld -Map), for its static functions")
    ap.add_argument("--mgl-map", help="the link map of minigl68k.library")
    a = ap.parse_args()
    data = open(a.samples, "rb").read()
    magic, ver, pc_off, lo, hi, probe, start, count, waits = struct.unpack(">9I", data[:36])
    assert magic == 0x43545753 and ver == 2, "not a ctw.samples file"
    game, mgl = symbols(a.game), symbols(a.minigl)
    if a.game_map:
        game = add_locals(game, a.game_map)
    if a.mgl_map:
        mgl = add_locals(mgl, a.mgl_map)
    # the probe is MiniGLDispatch->GLDrawArrays: the dispatch table's own static entry (the map's locals have it)
    probe_off = dict(zip(mgl[1], mgl[0])).get("R200_GLDrawArrays")
    if probe_off is None:
        raise SystemExit("R200_GLDrawArrays not found: give --mgl-map")
    mgl_base = probe - probe_off
    mgl_end = mgl[0][-1] + 0x10000

    def place(pc):
        if lo <= pc < hi:
            return "game", lookup(game, pc - lo)
        if mgl_base <= pc < mgl_base + mgl_end:
            return "minigl", "mgl:" + lookup(mgl, pc - mgl_base)
        if 0xF80000 <= pc < 0x1000000:
            return "rom", "ROM"
        return "other", "other" if pc != 1 else "(frame in another layout)"

    first, last = max(0, int(a.t0 * 500) - start), max(0, min(count, int(a.t1 * 500) - start))
    self_ = collections.Counter()
    where = collections.Counter()
    down = collections.Counter()   # outside the game's code: by the game's caller
    total = 0
    for i in range(first, last):
        pc, caller = struct.unpack(">2I", data[36 + i * 8:44 + i * 8])
        total += 1
        if pc == 0:
            where["waiting"] += 1
            down["(wait) " + (lookup(game, caller - lo) if caller else "?")] += 1
            continue
        kind, name = place(pc)
        where[kind] += 1
        self_[name] += 1
        if kind != "game":
            down[f"({kind}) " + (lookup(game, caller - lo) if caller else "?")] += 1
    print(f"{total} samples ({total / 500:.1f} s), PC at frame +{pc_off}; " +
          ", ".join(f"{k} {v * 100 / total:.1f} %" for k, v in where.most_common()))
    print("\nself (where the PC was):")
    for name, n in self_.most_common(a.top):
        print(f"  {n * 100 / total:5.1f} %  {name}")
    print("\noutside the game's code or waiting, by the game function that called down:")
    for name, n in down.most_common(a.top):
        print(f"  {n * 100 / total:5.1f} %  {name}")


if __name__ == "__main__":
    main()
