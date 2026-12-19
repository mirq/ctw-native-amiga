# Index the data directory once per run

## Problem (measured on the A4000, 2026-12-19)
The real game sat on the loading ring for more than 25 minutes. Four pause samples of the running game (debugger
stack scans, resolved against build/GTACTW) all sit in `GameFs::open` -> `Data_List` ->
`std::filesystem::recursive_directory_iterator` / `relative` / `weakly_canonical` / `stat`.

`GameFs::open(dataDir)` rebuilds its loose-file index with `Data_List(dataDir)`: a recursive walk of the whole data
drawer (1509 files) with `is_regular_file` and `fs::relative` (which canonicalises through the filesystem and, on
AmigaOS volume paths, fails after its stats) per file. About 50 places open their own `GameFs` (24 files). On the
A4000's DH1: (~0.7 MB/s sequential reads; directory and stat calls through the filesystem) each walk costs tens of
seconds, ~50 walks are minutes. The PC does the same walks, in milliseconds.

## Change
`port/src/os/gamefs.cpp`, `GameFs::open`: keep the index built for a directory in a function-local static map
(directory -> loose index) and copy it into the instance; build it only the first time a directory is opened. The
WAD open is unchanged.

Same results on the PC unless loose files are added to the data directory while the game runs, which the game
never does (the index was already a snapshot per instance). Not thread-safe; GameFs is opened from the main task
only (no OS threads in the port; the audio thread does not open files through GameFs).

## Test
`tests/gamefs_index_test.cpp` (ctest + Amiga `make test`): a synthetic drawer with `rom.toc`/`rom.wad` (empty TOC)
and a loose `.gxt`; the first `GameFs` finds it; a file added afterwards is not seen by a second `GameFs` on the same
directory (the index is built once); a second directory gets its own index.

## Verification
PC build + ctest; Amiga `make test`; on the A4000: time from start to the city with the change (before: > 25 min,
not finished), and `GTACTW-headless` load time (before: 212 s).

## Review log
### 2026-12-19, code review by a Claude Sonnet subagent (GLM/Sol not reachable from this session) - applied
- No blocker or major. Every GameFs user opens the data directory read-only; GameFs is opened from the main task
  only (no port code starts threads); the only static GameFs (showcase viewer) does not touch the cache at exit.
- minor, applied: an empty index (missing / half-copied directory) is not cached, so a retry after setup finds the
  files.
- minor, kept: the index map is copied into each instance (~1500 strings). The ~50 instances are short-lived
  locals of loaders; transient memory at load time only.
- minor, kept: the key is the directory string as given ("data" and "data/" are indexed separately; the game
  always passes the same string).
