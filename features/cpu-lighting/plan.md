# GL fixed-function lighting on the CPU in the GL bridge (for the Evergreen minigl68k)

## Why
On the A4000's Radeon HD 5450 the Evergreen `minigl68k.library` refuses every draw with lighting on
(backend_evergreen/library/eg_emit.c `Draw()`: stage 0x2101, "not yet: lighting, texgen, palette"), so the game's
world, props and characters, all drawn with GL lighting, never appear (features/hardware-acceptance/problem.md #0).
The bridge (amiga/src/gl_minigl_emul.cpp) already emulates what MiniGL lacks (DXT, VBOs, colour mask); lighting is one
more such GL feature. GL specifies the per-vertex lighting result exactly, so computing it on the CPU and handing
MiniGL the lit colour with lighting off draws what GL would (Gouraud interpolation of per-vertex colours either way).

## What the game uses (port/src/world/worldrenderer.cpp, props.cpp, gfx/character.cpp, game/plugins.cpp)
One directional light, GL_LIGHT0 (position w = 0, ambient 0, diffuse from the timecycle, specular 0), the scene
ambient (GL_LIGHT_MODEL_AMBIENT), one-sided, GL_COLOR_MATERIAL with GL_AMBIENT_AND_DIFFUSE from the current colour
(one glColor per draw), GL_NORMALIZE. Normals from a GL_FLOAT normal array (world blocks, a VBO) or glNormal3fv in
Begin/End (props, characters). No glMaterial, no colour arrays, no spot or positional lights, no texgen.

## Formula (GL 1.5, 2.14.1, specular 0 because the material's default specular is 0)
for each vertex: Ca, Cd = material ambient / diffuse (the current colour where colour material selects it, else the
defaults 0.2 / 0.8); n = normal transformed by the inverse transpose of the modelview's upper 3x3 at the draw,
normalised if GL_NORMALIZE (GL_RESCALE_NORMAL: scaled by GL's factor); for each enabled light i (directional only):
L = normalize(light position in eye space, transformed by the modelview current at its glLightfv);
colour = Ecm (0) + Acs * Ca + sum_i (Acli * Ca + max(n . L, 0) * Dcli * Cd); rgb clamped to [0,1], alpha = Cd alpha.

## Change (amiga/ only)
1. Shadow: glLightfv (GL_POSITION eye-space via GL_MODELVIEW_MATRIX at the call, GL_AMBIENT, GL_DIFFUSE), glLightModelfv
   (GL_LIGHT_MODEL_AMBIENT), glLightModeli (two-side), glColorMaterial (already). Passed on to MiniGL unchanged.
2. `GlMiniGL_SetCpuLighting(bool)`, called by host_amiga after install: on when the library's ID string names
   Evergreen, or with `CTW_CPULIGHT=1` (`=0` forces it off).
3. glDrawArrays with GL_LIGHTING on: lit colours for [first, first+count) into a kept ubyte RGBA array (grows to the
   largest draw, never shrinks: no per-frame allocation), MiniGL lighting off, colour array on for the draw (the
   existing chunking unchanged), then colour array off, lighting back on, the current colour put back.
4. Begin/End with GL_LIGHTING on: MiniGL lighting off for the block; each vertex (and a replayed one when a block is
   split) gets its lit colour; at End lighting back on and the current colour restored.
5. Configurations outside the formula (a positional light, two-sided lighting, glMaterial calls) are passed to MiniGL
   unchanged (Not ported: they fail on Evergreen as before) - none is used by the game.
6. gen_gltable.py EXTRAS: glColorPointer (the game never calls it).

## Cost
Per lit vertex: a 3x3 transform, a sqrt, a dot, ~12 multiplies. The world draws ~10-30k lit vertices per frame:
a few ms to ~20 ms on the 68060; measured on the machine (MINIGL_PERF, the fps meter).

## Test
gl_bridge_test (vamos), against the fake: a lit DrawArrays sends the formula's colours as a colour array with lighting
off and restores lighting and the current colour; Begin/End sends per-vertex lit colours; the modelview at glLightfv
and at the draw are both used (a rotated light); NORMALIZE vs not; off when cpu lighting is off; the colour array
storage is reused (no growth on a second draw of the same size).

## Verification
make test; on the A4000: the city drawn (photo), the fps meter's reading, MINIGL_PERF counters.

## Review log
### 2026-12-19, code review by a Claude Sonnet subagent (GLM/Sol not reachable from this session) - applied
- No blocker or major: normal matrix, light transform, RESCALE factor, material defaults, clamp, state restoration,
  Push/PopAttrib, the split and replay paths checked against GL 1.5 2.14.1 and the game's call sites.
- applied: a normal array of another type than GL_FLOAT (or with its storage gone) is not lit with one constant
  normal: the draw goes to MiniGL unchanged; the unused litPrepare parameter removed.
- open, to measure on the A4000: the cost of relighting every lit draw each frame (the world's static vertices are
  relit per list pass); the fix if it matters is caching lit colours per draw while the light and matrix are unchanged.
- kept: the colour storage grows to the largest index seen (zero-filled once per new high-water mark, in-frame);
  colour-material modes EMISSION/SPECULAR and glLightf spot cutoffs are not shadowed (the game uses none of them).
