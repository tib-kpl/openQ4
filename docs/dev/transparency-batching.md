# Transparency batching and overdraw capping

Technical reference for `REN-29`. Scheduling and acceptance stay in
`docs/dev/roadmap/modern-rendering.md`.

Both features are off by default and act on BSE particle surfaces only.

| CVar | Default | Meaning |
|---|---|---|
| `r_transparencyBatching` | `0` | sorts particles of all emitters together and merges equal draws |
| `r_transparencyOverdrawCap` | `0` | keeps the nearest layers per screen tile and optical stream |
| `r_transparencyMaxLayers` | `8` | layers kept per tile and stream |
| `r_transparencyTileSize` | `64` | tile edge in pixels; the default doubles at 1440p and triples at 4K |
| `r_transparencyMinTileCoverage` | `0.20` | smaller particles are never dropped |
| `r_transparencyOpacityCutoff` | `0.96` | smoke this opaque ends a tile early |
| `r_transparencyCapSkip` | `1` | `1` leaves a view uncapped while capping it would not repay its CPU time; `0` always caps; `2` never caps, which is the picture a fade starts from |
| `r_showTransparencyOverdraw` | `0` | `1` draws the tile heat map, `2` prints statistics |

`rendererTransparencyStatus [verbose|capture]` prints the last view's numbers.
`capture` writes the next view's primitives to `transparency/quads_<frame>.tbq`
under the save path.

## Files

- `src/renderer/TransparencyBatchCore.h` is the backend-neutral algorithm. It
  knows nothing of the engine and is tested natively.
- `src/renderer/TransparencyBatchSimd.h` holds the four-wide vector types
  (SSE2, NEON and scalar) and the AVX2 runtime check.
- `src/renderer/TransparencyBatch.cpp` reads and rewrites the draw surface list.
  It runs once per view after `R_SortDrawSurfs`, in front of both backends.
- `src/renderer/TransparencyBatchCapture.h` is the capture file format.

## Stages

1. **Gather.** The surfaces are split into quads from their indexes alone.
   Vertices are only read for their positions and opacity.
2. **Project** (`ProjectTransparencyPrims`). Each primitive gets its screen
   outline, depth and tile range. Ranges may run on separate threads.
3. **Estimate** (`EstimateTransparencyCap`). Tile rectangles are added into a
   difference array, whose prefix sum is the layer count of every tile. That
   gives the peak, the expected saving, and whether capping can drop anything.
4. **Plan** (`PlanTransparencyBatches`). Primitives are radix sorted by depth
   and visited front to back. Every stream keeps one bit per tile for "full" and
   a bit-sliced counter per tile, so a whole row of tiles is updated with a few
   integer operations. A primitive whose tiles are all full is rejected before
   its edges are computed, except while the cap fades with batching.
5. **Emit.** Only survivors are written, straight into frame memory.

Tile coverage, the separating-axis test and corner evaluation have scalar,
four-wide and (for the tile test) AVX2 versions. They perform the same
operations in the same order and use no fused or approximate instructions, so
their output is bit-identical. `openq4-transparency-batch` compares the emitted
streams byte for byte. Keep it that way: a difference would make a demo, a
second eye or a bug report depend on the CPU.

`BatchConfig_t::exactTileStats` counts every layer over every tile. That is only
needed for display and turns the early reject off, so it follows
`r_showTransparencyOverdraw`.

## When capping is skipped

`r_transparencyCapSkip` compares the expected fill saving, priced per pixel by
GPU class (`GpuNanosecondsPerPixel`), with the expected CPU cost
(`EstimateCapCostNs`). Both prices were measured in running games. They only
decide whether capping runs, never what it draws.

- Capping starts when the saving is 1.5 times the cost, and stops after 60
  frames in a row below 0.75 times.
- With `r_transparencyBatching 1` an uncapped view is still batched. The cost
  counts only what capping adds to that. `canDrop == false` proves that capping
  would change nothing, and such a frame is always skipped.
- With `r_transparencyBatching 0` an uncapped view takes the classic path and is
  only estimated every 8th frame, so a view that is not worth capping costs next
  to nothing. The cost counts everything (`EstimateUnbatchedCapCostNs`): the
  exact depth order also splits the emitters into many more draws.

Capped and uncapped pictures differ, so a view that is on screen never changes
from one to the other at once. A fade takes `CAP_FADE_STEPS` (64) frames. What the
cap keeps is the same in every one of them, the last frame is the ordinary capped
picture, and capping stops the same way in reverse. The strength scales vertex
alpha or colour, whichever the material's blend needs. A stage that ignores vertex
colour cannot fade: its primitives leave when their strength passes one half.

With batching, the primitives that the cap drops are still drawn, weaker from
frame to frame. The farthest go first, in proportion to the pixels they fill.
Smoke hides what is behind it, so the nearest dropped smoke makes most of the
difference and gets half of the time.

Without batching the fade also has to lead from the classic draw order to the
depth order (`ScheduleInOrder`). What the cap keeps is drawn first, stronger from
frame to frame, and the whole classic picture follows, weaker by the same share.
Nothing moves to another place in the order, so every primitive changes evenly.
Translucent surfaces that are not batched stay where they are.
`PrimitiveSet_t::breaks` and `BatchRun_t::breaksBefore` tell where that is. A
frame of such a fade fills as much as the uncapped picture and what the cap keeps
together.

In both cases fire leaves ahead of the smoke. The classic order may hide a fire
behind smoke that is farther away, and dense fire has many layers that the cap
drops. If the smoke went first, the full fire would flash up in between.

A view with no earlier frame, for example after a map load, starts capped.

Batching has steps of its own. It draws whole groups in depth order, and a group
that merges or splits changes the order of overlapping smoke and fire. That
happens in any moving scene, and a fade can trigger it too.

The second eye and the subviews of a frame follow its first main view. So the
decision also moves in steps while that view has no particles or nothing to drop:
a mirror may still show some.

## Checks

- `openq4-transparency-batch` (Meson test) covers the algorithm, vector parity,
  a direct model of the cap, the estimate, the fade and threaded use.
- `openq4-transparency-batch-benchmark [--iterations N] [capture.tbq ...]` times
  every stage and vector level on synthetic sets and on captures.
- `tools/tests/renderer_transparency_batch.py` runs the live checks. See its
  `--help` for the cases. `off` and `parity` compare whole captures with those
  of another build, and `fade` compares every frame of a fade with the
  frame-to-frame change of the same scene in motion, and with both ends of the
  fade, and checks that a mirror fades too when the main view stops
  capping. A run without active Vulkan validation or OpenGL debug output fails.

A quad twisted into a bow tie can lie outside its own edges in every tile.
Capping then treats it as off screen, so such a quad disappears while capping
runs.
