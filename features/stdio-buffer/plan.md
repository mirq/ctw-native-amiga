# Larger stdio buffers for files read by the game (Amiga only)

## Measured (A4000, DH1:, idle machine, 2026-12-19)
20 MB of game.pak read in 64 KB requests:

| method | time | rate |
|---|---|---|
| fread, newlib's default buffer | 17.2 s | 1.22 MB/s |
| fread, setvbuf 256 KB | 9.7 s | 2.2 MB/s |
| dos.library Read, 64 KB | 8.9 s | 2.4 MB/s |

(A first run of the same benchmark while the game was still running gave 350 s for the default buffer: CPU and disk
contention, not a property of stdio. Discarded.)

## Change
amiga/src/amiga_stdio.cpp, linked into every program with `-Wl,--wrap=fopen` (amiga/Makefile STACK_OBJ/STACK_LD):
read-only streams ("r", "rb") get a 64 KB buffer (setvbuf, newlib allocates and frees it). Writes unchanged. No port
code changes. 64 KB, not 256 KB: a small read after a seek refills the whole buffer (Pak::readPrefix seeks per
resource), so a larger buffer costs more per small resource.

## Result
GTACTW-headless on the A4000: loading 61.951 s -> 59.341 s; 600 walking ticks 22.94 s -> 20.94 s (38.2 -> 34.9 ms per
tick, part of the ticks streams the city from game.pak). Small: the load is not dominated by sequential reads.

## Review log
### 2026-12-19, code review by a Claude Sonnet subagent (GLM/Sol not reachable from this session)
- major (answered by measurement): every seek (Pak::readPrefix, Wad, DxtBin, mp3 streams) discards the buffer and the
  next fread refills 64 KB, up to 16x read amplification for a 4 KB resource. The headless load, which is mostly such
  seek+read pairs on game.pak, still got faster (62.0 -> 59.3 s) and so did the walking ticks (38.2 -> 34.9 ms); a
  smaller buffer (16 KB) is the knob if a texture-heavy phase shows the opposite.
- minor: ~64 KB per open read stream (game.pak, rom.wad, dxt.bin, live mp3 streams): a few hundred KB.
- setvbuf before any I/O is valid; newlib frees the buffer at fclose; "r+"/"rb+" skipped; calls inside libc.a not
  wrapped (acceptable).
