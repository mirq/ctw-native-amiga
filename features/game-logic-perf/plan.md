# Game logic performance on the A4000

## Why

Measured on the A4000 (TF4060, Radeon HD 5450), KEN_A01 gameplay, audio off, after gpu-vertex-work:
18 frames in 10.3 s (572 ms a frame). The GL bridge takes 195 ms of it (glDrawArrays 117, glBegin 72, swap 6).
The remaining ~378 ms is outside the bridge and was never timed.

`Game::run` steps the logic at a fixed 30 Hz: `acc` gains the frame's wall time, capped at 0.25 s, and
`tick()` runs while `acc >= 1/30`. At 572 ms a frame the cap is hit every frame, so **each rendered frame runs
7 ticks**. The time outside the bridge is therefore 7 x (one tick) + the CPU side of `render()`. A tick that costs
more than 33 ms on this machine keeps the loop at the cap for good: making the frame faster just runs fewer
ticks, it does not show up 1:1 in fps. So the numbers to get first are: ticks per frame, the cost of one tick,
and which parts of a tick cost what.

## Step 0: measure (this change)

A section profiler for the engine, `port/src/os/prof.h`, header only:
- `PROF_SCOPE("name")` times a C++ scope; `PROF_LAP("name")` gives the time since the previous mark to `name`
  (the segment that just ended), so a long function is split by inserting one line between its statements.
- A fixed table of 64 sections, registered on first use through a function-local static. No allocation.
- Off by default: every mark tests one bool and does nothing else. The PC build never turns it on, so the PC
  game does exactly what it did (no time reads, no state change).
- The Amiga host turns it on at start (`CTW_PROF=0` turns it off) and its 10 s report prints the sections
  merged by name, largest first, as ms per rendered frame and calls per frame, then resets them.

Marks:
- `Game::run`: laps for the event pump, all of `tick()`'s calls (the tick count), `render()`, the swap.
- `Game::tick`: a scope for the whole tick; laps after each group of calls in both the on-foot and the
  in-vehicle path, with the same names in both (traffic, vehicle act, peds, collisions, integrate and damage,
  projectiles and reactions, world objects, particles, camera, sectors, population, world tick, stream,
  car generators, far cars and sector GC, sound, plugins, and the front part: fades, HUD text, touch,
  minigames, events, act structure, mission).
- `Game::render`: one lap for its CPU work before the world draws and one for the rest at first; split further
  only if render turns out to be the larger part.

Verified by: the PC build and ctest (unchanged results), `make test` under vamos, a unit test of prof.h
(off: nothing recorded; on: laps and scopes sum, merge by name), and one gameplay run on the A4000.

## Step 1+: decided from step 0's numbers

Candidates, to be confirmed or dropped by the measurement:
- **The catch-up cap.** 7 ticks per frame is a property of the host's slowness, not of the game. A port
  setting that lowers the 0.25 s cap on the Amiga (fewer ticks per frame, the game runs slower than real time
  when the machine cannot keep up) changes no game logic, only how much wall time is simulated per frame.
  The PC keeps 0.25 s. This trades game speed for frame rate; it needs the user's agreement.
- The most expensive subsystem(s) of a tick: profile inside them (the same marks), then optimise the code
  that runs per entity per tick (allocation in the loop, repeated searches, 64-bit math on the 68060,
  float/double conversions, `std::map` lookups) while keeping the results bit for bit (the port is 1:1 with
  the original: no approximations). Each optimisation gets a regression test that compares old and new on
  synthetic input.
- Render's CPU side, if it is large.

## Rules kept

PC behaviour bit for bit; Amiga paths gated; no per-frame heap allocation; no game data committed; measured
on the A4000 before anything is called faster.

## Step 0 measured (A4000, KEN_A01, audio off, 2026-12-20)

`tick (all)` runs 7 times every rendered frame: the cap is hit all the time, as predicted. Gameplay (the
sinking car, before any fix), ms per rendered frame:

| section | ms/frame |
|---|---|
| render (all) | 312 (world.render 234 of it, GL bridge included) |
| tick (all), 7 ticks | 274 |
| of which world objects: doors, garages | **151** (21.5 ms a tick) |
| collideCars, prop impacts | 23 |
| death, camera | 19 |
| peds.update | 18 |
| player advance | 16 |

One clock read costs 33.4 us on the A4000 (`clock_gettime` through timer.device; Host_Init prints it): about
60 marks a tick x 7 ticks is ~14 ms a frame with the profiler on, and each section carries 33 us a call.
`CTW_PROF=0` removes it; the fps above are with it on.

## Step 1 done: the garage door scan

`Garages::process(Game&)` called `Collision::visitLoadedProps` every tick: a `std::function` call for every
placement of every collision cell loaded so far, to find the kind-1 ones (the garage doors). Loaded cells are
never dropped, so the scan grew with the session. Now `Collision` indexes each cell's kind-1 placements when the
cell loads and `visitLoadedDoorProps` visits only those, in the same cell and placement order. For any other
placement `Garages::doorOf` returned -1 and the visitor did nothing, so the garages see exactly what they saw.
Engine and game code, PC included: same behaviour, less work.

| | before | after |
|---|---|---|
| doors, garages | 150.7 ms/frame | 7.9 ms/frame |
| tick (all) | 274 ms/frame | 128 ms/frame |
| gameplay | 1.4-1.8 fps | 2.0-2.5 fps |
| city cutscene | 3.1-3.4 fps | 5.4-5.7 fps |
| from start to gameplay | ~614 s | ~545 s |

## Next (from these numbers)

- Render is now the larger half (324 ms, world.render 248 of it with the GL bridge's ~190): the per-draw cost in
  the driver (about 1.5 ms a lit draw) and the 31 ms `renderLights` glBegin block.
- Logic, 128 ms a frame (18 ms a tick x 7): collisions 22, camera 20, player advance 16, peds 12 per frame;
  each needs marks inside before anything is changed.
- The catch-up cap: unchanged; any change to it changes game speed and needs the user's agreement.

## Step 2: the collision lookups every system shares

PC gprof (pgbuild in the scratchpad, `--newgame --frames 40000`, the same KEN_A01 drowning as the A4000 run):
`Collision::candidates` is the top function (13.5 %), `Collision::cell` the third (7.4 M calls, 185 a tick),
and both sit under peds.update, player advance, the camera, vehicle integration and local area: the A4000's
largest logic sections. No 68060-trapped instructions in the build (checked: no 64-bit mul/div, no FPSP ops).

1. `Collision::cell`: `cells_` (a `std::map`, a log2(N) walk that grows with the session) becomes a flat
   140 x 100 table of `unique_ptr<Cell>` (keys cx * 100 + cy; cx < 140 is the map's width, larger keys go to
   an overflow map). A small wrapper keeps the map's interface the tests use (`[]`, `at`, `erase`, `clear`,
   `find`/`end`), so the table is the storage itself and cannot go stale.
2. `candidates(..., physicalProps = false)` (vehicles, rigid bodies): `separate` loops over every prop of the
   cell for every box, cylinder and mesh (boxes x props per cell). Instead, once per cell per call, a bitmap
   of the shape indices that belong to physical props (a reused member buffer) is filled from `propShapes`,
   then each shape is one lookup. Same answer for any `propShapes` (the tests edit them directly).
3. The eleven `Candidates cand;` locals become function statics: their vectors were reallocated on every
   query (883 k reallocations in 40 k ticks); the rule is no per-frame heap allocation. No call site recurses
   into itself while it holds its candidates.

Candidate order, and so every result, is unchanged. Tests: the existing collision, peds, vehicle and
regression tests; one new check that physicalProps=false drops exactly the physical prop's shapes when the
cell has several props. Then one A4000 run.

Step 2 measured (A4000, KEN_A01 drowning, 636 s; profiler on; before = step 1's 627 s run):

| section (ms/frame, 7 ticks) | before | after |
|---|---|---|
| tick (all) | 128.1 | 115.3 |
| collideCars, prop impacts | 21.9 | 19.4 |
| death, camera | 19.5 | 17.8 |
| player advance | 15.6 | 14.8 |
| peds.update | 11.9 | 9.0 |
| radio, local area | 7.0 | 5.1 |

Gameplay 2.0-2.4 fps (unchanged within noise: render 282 ms/frame dominates). PC: same frames at 1500, 2200 and
3000 ticks of `--newgame` before and after, and the same `--trace` log. The lookups were ~10 % of logic on the
68060; the rest is the narrow-phase maths inside those sections.

## Step 3: the narrow phase (from per-function marks on the A4000)

A diagnostic build with `PROF_SCOPE` at the top of the suspects (not committed), A4000 638 s, ms per frame of
7 ticks: `PropDynamics::checkImpacts` 19.5 (all of "collideCars, prop impacts"; collideCars itself 0.5),
`FollowPedCam::update` 21.9 (of it `sweptSphereHitsBoxes` 10.0, `staticLine` 9.3 for 2 calls a tick,
`CameraObstruction::count` 4.1), `Player::integrate` 18.9 (player and peds; `constrainByCollision` 15.9),
`Collision::candidates` 14.8 for 16 calls (0.9 ms a call).

1. `candidates`: before each 64-bit squared-distance test (cylinders, rotated boxes, triangles; the 68060 has
   no 32 x 32 -> 64 multiply, gcc builds each from 16-bit products), reject with 32-bit compares when one axis
   distance alone is at least the reach (then its square alone is not below reach squared). Exact.
2. `staticLine` (`lineHitsBoxes` left: no calls in these runs): before each shape's swept test, reject the shape when the segment's
   bounding box, grown by the shape's extent plus a margin of 8 units, misses it (boxes: centre +- (hx + hy)
   when rotated, which bounds any rotation; cylinders: x, y within r; triangles: their three vertices' box).
   A hit's point lies on the segment (to within 1 unit of fixed-point rounding: the interpolation's error is
   at most 4096 / den, den >= 1) and inside the shape (boxes: 0.2 units of the face; triangles: 0.1 units of
   the plane), so the margin only ever skips shapes the swept test rejects. Only for segments under 64 units
   on every axis (plan review 4: on longer ones the Q12 reciprocals' error grows with the length squared, and
   the cylinder's products overflow). Checked by a PC build that runs both and aborts on any difference:
   2.1 M shape tests over `--newgame` 40 k ticks and a 20 k-tick drive, none differ, 86 % skipped.
4. `PropDynamics::checkImpacts`: the car's `boundRadius()` and `speed()` (a square root each) are taken once
   per car and again after each `hit`, instead of once per nearby prop.
3. `PropLibrary::footprint`: the result is cached in the prop's `Def` on first use (a prop's shapes never
   change after loading; the tests set theirs before ticking).

Step 3 measured (A4000 635 s, release build without the diagnostic marks; before = step 2's 636 s run):

| section (ms/frame, 7 ticks) | before | after |
|---|---|---|
| tick (all) | 115.3 | 96.9 |
| collideCars, prop impacts | 19.4 | 6.8 |
| death, camera | 17.8 | 12.6 |
| player advance | 14.8 | 13.8 |
| peds.update | 9.0 | 9.5 |

PC: `--newgame` frames 3000 and 6000 and a 2500-tick drive identical to step 2's build, same `--trace` logs (an
empty mods folder on both: the bundled plugins change later frames by themselves).

## Review log

- Plan review 1 (Claude Sonnet standing in for GLM/Sol): the 7-tick reasoning holds. Applied: no guard on the
  mark statics (constant-initialised `int`, registered on first use), names merged at registration, the table
  overflow counted, the clock read's cost printed, the on-foot input split from the player's movement. Not applied:
  "laps lose time across tick boundaries": `tick (all)` is a scope with its own start time, and `run` marks before
  render.
- Code review 2 (garage door index): no findings; a test that injects a kind-1 prop into `cells_` directly
  must seed `doorProps_` too (done in the one fixture that does).
- Code review 1 (profiler): applied the lap before the early return after leaving a car and the mark before the
  first frame; the swap lap renamed to say the report is in it.
- Plan review 3 (Sonnet, step 2): no blockers. Applied: `cachedCells()` needs the table's size (a counting
  `size()`), the bitmap clamps to the vector sizes and never adds first + count, a test with several props and
  a range past the end that checks the order.
- Code review 3 (Sonnet, step 2): no blockers or majors; candidates() does not nest, no static Candidates site
  re-enters. Minor left: the bitmap is refilled for cells without prop shapes.
- Plan review 4 (Sonnet, step 3): the margin argument fails for long segments (Q12 reciprocal error grows with
  the length squared; cylinder products overflow): applied, the rejection only below 64 units per axis. Item 1
  exact for any sign of the reach (it uses |reach|); the footprint cache is safe for the tests (set before use).
- Code review 4 (Sonnet, step 3): no blockers or majors. Minors: the new staticLine check does not separate the
  cheap rejection from the swept test (the PC differential run is the evidence; recorded above); the plan
  named `lineHitsBoxes` (left unchanged, corrected); the footprint cache is stale if a Def's shapes change after
  first use (none do). checkImpacts' cached square roots reviewed separately: identical.
