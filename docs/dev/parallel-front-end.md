# Parallel renderer front end

The front end turns a game view into draw lists: it finds the visible areas,
entities and lights, animates models, builds the triangles each light reaches,
builds stencil shadow volumes, evaluates materials, deforms surfaces and
projects decals. Several of these steps run on the foreground lane of the
[job system](parallel-job-system.md). This document describes the rules they
follow, the stages added last (light interactions, material deforms and decals,
small effects) and how the result is checked.

## Rules

- The serial walk over a view's entities is the only code that decides, links,
  counts, allocates zone memory or hands out vertex cache memory. Workers only
  compute geometry, and write it where they were told to.
- A worker writes to its own frame slab (`idScopedFrameAllocWorker`,
  `src/renderer/FrameMemoryArena.h`). The slabs are emptied with the rest of the
  frame memory, so nothing built by a worker outlives its frame; what must live
  longer is copied by the main thread when it publishes the result. The Vulkan
  render thread takes jobs of a wave while it waits for its own
  (`r_vkRenderThread` 2). A set worker slot therefore always means the slabs of
  the frame being built, also on that thread, which otherwise allocates from the
  frame it draws.
- The main thread publishes in the serial order. Draw surface order, vertex
  cache order and every performance counter are the same with and without
  workers.
- A wave runs only when its estimated cost is worth waking workers. Work below
  that stays on the main thread, through the same code, and what a wave would
  need gathered for it is not gathered either.

## What a wave is worth

On the measured machine (a Core i7-13700H) a wave costs its caller about 45
microseconds before it does anything, and the work itself takes the workers two
to four times as long as the main thread: they are often efficiency cores, and
the vertices they read were last touched by the main thread. What they write has
to come back the same way if the walk reads it again. So a wave pays when a
worker does everything there is to do with a piece of data and leaves the main
thread little to read. Skinning 64 monsters in a wave and nothing else made the
front end 40 to 50 microseconds slower. With the face planes, the vertex streams
and the stencil volumes done on the workers as well, the same crowd on
`airdefense1` takes 2.6 instead of 3.8 milliseconds on OpenGL and 3.0 instead of
4.3 on Vulkan (means of 1,500 and 1,000 pairs of neighbouring frames), and its
99th percentile falls by 21 and 43 percent. The back end gets the streams from
other cores too; with it the whole frame is 0.9 and 1.2 milliseconds shorter.

`R_FrontEndWave_Run` and `R_FrontEndPrep_Run` hold every wave of the front end
to `r_parallelFrontEndMinCost`, by estimates in nanoseconds that were measured on
the stock maps. The waves of a whole view (portal culling, the scissors of its
entities, the preparation of its lights) are far below the limit there: culling
all of a large view to its portals takes 10 to 35 microseconds. With the default
limit scenes with a dozen monsters (`combat_airdefense1`, `hub2`, Horde) run the
serial front end; deciding that takes 3 to 9 microseconds. A limit of 300 let the
interactions of `combat_airdefense1` be shared, 0.4 milliseconds of work, and
gained nothing.

Portal culling decides before it collects its pairs, by what the views before
needed, because collecting them costs more than culling a small view.

## Animated models

`R_PrewarmDynamicMD5ModelsParallel` skins the animated models of a view in one
wave, before the walk asks for them: those the view draws, and those it does not
draw but whose shadows reach into it (`R_EntityWantsUndrawnModel`). In a crowd
two of three skinned surfaces belong to the second kind, which only needs
positions.

The worker that skins a surface still has its vertices in its cache, so it also
does everything else the walk would do with them (`R_PlanSkinnedSurface`):

- the face planes, where a light will select triangles or cast a volume by them;
- the ambient vertex stream of a drawn surface;
- the shadow vertex stream of a surface that casts a stencil volume.

The streams go straight into the frame's temporary memory of the vertex cache.
The main thread adds up what the wave needs (`FrameStreamLayout.h`), reserves it
in one piece (`idVertexCache::OpenFrameTempBlock`), and afterwards turns each
part into an ordinary cache block, in serial order (`FrameTempInBlock`). The
piece is a range of the persistently mapped upload buffer, a range mapped with
`glMapBufferRange` for the length of the wave where buffers are not mapped
persistently, or a part of the Vulkan back end's client-side arena, which its
upload rings are filled from. Where none of these can be written directly, where
the frame's memory has no room for the whole wave, or where the render thread may
still draw an earlier frame (`r_vkRenderThread` 2 while frames overlap), the
wave runs without streams and the walk fills the cache as it always did.

Shadow vertices of an animated pose live in temporary memory in the serial front
end as well. They used to take a static buffer each, several hundred a frame in a
crowd. `srfTriangles_t::tempShadowCacheFrame` marks such a block, as
`tempAmbientCacheFrame` does for ambient vertices; a surface that is drawn again
in a later frame without a new pose gets a lasting block.

What the walk will want is a guess, and a wrong one costs time and nothing else.
The hard part is stencil volumes: while shadow maps are on, the walk settles late
and light by light which lights still need volumes. A light therefore remembers
the last frame in which something that moves had a volume built for it
(`idRenderLightLocal::castVolumesFrame`), and the waves go by that.

## Light interactions

A wave over the view's entities runs before the walk. The worker that has an
entity goes over the interactions the walk will visit and computes what each of
them will need (`R_PrepareEntityInteractions`): the view test and scissor of its
shadow frustum, the light triangles of its surfaces, and the stencil volumes of
its shadow casters. The same wave evaluates the registers of the entity's
ambient materials, which otherwise have a wave of their own.

It pays because of the volumes. Selecting triangles for light alone is a small
part of the walk, and reading the prepared lists from another core costs most of
it again, so a scene without volumes stays below the limit and serial. In the
crowd scene the walk builds some 400 volumes a frame, a third of its time.

The main thread does not look at an interaction to decide whether the wave is
worth it. The walk adds up, for each entity, an estimate of the work its
interactions were (`idRenderEntityLocal::interactionWork`), whoever did it, and
the next view goes by that. Linking a new interaction raises the estimate, and
an entity that needed almost nothing is left to the walk.

The walk then asks for a result where it would have computed one. A result
carries the inputs it was computed from (triangles, material, tangent state,
entity transform, bounds and shadow flags), and the walk computes the value
itself when any of them has changed, for example because an entity callback ran.
A wrong guess about what the walk needs therefore costs a worker's time and
nothing else.

Not prepared, and computed by the walk as before:

- models whose geometry is not settled when the wave starts (an entity callback
  or an animated model that has not been instantiated yet);
- static, exactly clipped shadow volumes (models over 3000 units), overlays and
  volumes of moving things for a light that built none in the last two frames;
- packed MD5R geometry.

Shared inputs that are created on first use, such as the face planes of a static
model, are never created by a worker: a surface without them is left to the
walk, which derives them once. An animated model gets its planes with its
skinning. A surface removed by occlusion culling (`occludedSurfaceMask`) is not
prepared for light.

The loops themselves are in `src/renderer/InteractionPrepCore.h`. They take
plain arrays, allocate nothing, and select triangles without a branch each,
since which triangles of a character face a light is close to random.

## Material deforms and decals

A deform or decal surface is added to the draw list at its place in the walk
with its geometry pending. After the walk, workers build the pending geometry
(`R_BuildDeformGeo`, `idRenderModelDecal::BuildDrawPayload`) and the main thread
publishes it in the order the surfaces were added (`R_PublishDeformGeo`,
`PublishDrawPayload`). The serial front end runs the same two steps on one
thread. A decal that turns out to have nothing to draw is taken back out of the
list. A view that a GUI draws from inside another view's walk finishes its own
pending surfaces and leaves the outer ones alone (`idPendingSurfaceScope`).

Deforms that need the main thread report `DEFORM_SERIAL` from the build step and
are built there.

## Effects

The effects system used to hand every effect to a job of its own. Most effects
are a few particles, and a wake costs more than they do. Consecutive effects now
share a job of similar estimated cost, and a view whose effects cost less than
`bse_parallelMinCost` in total is built on the main thread.

## Batches

`src/framework/ParallelBatchPlan.h` cuts an ordered list of items into
consecutive batches of similar estimated cost, none smaller than what is worth a
wake, and no more than three for each thread of the wave. The cut depends only
on the costs, never on timing.

## Controls

| Name | Default | Meaning |
| --- | --- | --- |
| `r_parallelFrontEnd` | 1 | every parallel stage of the front end |
| `r_parallelFrontEndStages` | 3 | 1 = light interactions, 2 = deforms and decals (the numbers add up) |
| `r_parallelFrontEndMinCost` | 600 | estimated microseconds of a wave below which the main thread runs it alone; 0 = always share |
| `r_parallelFrontEndVerify` | 0 | the main thread computes every used light-interaction result again and compares; under Vulkan also every vertex stream a worker wrote (mapped GL memory cannot be read back) |
| `bse_parallelMinCost` | 300 | the same limit for effect geometry; at 160 a wave neither gained nor lost |
| `r_showFrontEndDigest` | 0 | prints hashes of each view's draw lists and counters; 2 = also one line for every surface |
| `r_stableViewOrder` | 0 | groups a view's entities by model name instead of model address, so two processes draw in the same order |

`rendererFrontEndPrepStatus [reset]` prints, for each stage, the waves, batches
and items run, the results used, the waves kept serial, the results checked and
found different, the estimated, worker and wall time, and how many batches the
Vulkan render thread took (`onRenderThread`). With
`r_parallelFrontEndVerify` it also prints what the main thread needed for the
same results (`serialUs`), which is what the estimates should be near. The line
`skinning` counts the skinning waves, the surfaces they skinned, those of them of
models that only cast shadows, the vertex streams used, their bytes, and the
waves whose streams found no room (`refused`).

## Checking it

`openq4-front-end-prep` tests the batch planner and the interaction loops
against plain reference versions, and runs them from many threads. It also lays
out streams of a wave and has many threads write them side by side. It is part of
the ThreadSanitizer lane. `--bench` prints what a wave and the loops cost on the
machine at hand.

`tools/tests/renderer_parallel_frontend.py` runs the game:

- `--mode toggle` draws a stopped scene serially, in parallel and serially
  again, with every interaction made anew. The captures, the draw lists and the
  counters must be the same. Two moments are captured. A monster that stands still
  is drawn from lasting streams that the main thread made; only the frame that
  poses it draws the streams of the skinning worker, so a wrong stream shows there
  and nowhere else. The stages are forced on; with `--shipped` the default limit
  decides, as it does for players, which also draws views whose shadow casters
  were tested and then left to the serial walk. Making the interactions anew takes
  the decals off the world, so `--case decals` leaves that out.
- `--mode jobs` plays the same fixed-step game with `jobs_enable` 0 and 1 and
  compares the draw lists at stopped moments, and captures of the frame that poses
  the monsters.
- `--mode horde` runs a client in a Horde game with every result checked.
- `--mode soak` goes through several maps, `vid_restart`s and window sizes.
- `--mode perf` times the front end against another build.
- `--mode pair` switches between two settings on alternate frames of one run and
  reports the difference between neighbouring frames, which survives the noise
  of a busy machine much better than two separate runs do. It prints how far the
  answer moves from one run to the next. The console buffer holds about 1,000
  frames of it (`--frames`).

An AddressSanitizer build also reports any use of slab memory that does not
belong to an allocation of the current frame.

A view's entities are grouped by the address of their model, as Quake 4 did, so
two processes draw surfaces of equal sort in different orders unless
`r_stableViewOrder` is set. Effects draw their random seeds from the wall clock
and never match between processes. The shadow LOD (`r_lod_shadows`) holds a
shadow for a number of frames that depends on how many the process has drawn, its
loading screens included, so a distant monster may cast in one process and not in
the next; `--mode jobs` turns it off.
