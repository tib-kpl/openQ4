# Photometric light profiles (REN-30)

A light material may name an IESNA LM-63 (`.ies`) file. The light then shines
with the measured distribution of that luminaire: a projected light through a
projection image baked for its own frustum, a point light through an image looked
up by direction. OpenGL and Vulkan draw the same images in every lighting path.
No shipped material names a profile, so stock scenes are unchanged. The plan entry
is REN-30 in the [roadmap](roadmap.md#modern-rendering-engine).

## Authoring

```
lights/mymod/downlight
{
	openQ4LightProfile
	{
		ies			"lights/ies/downlight.ies"
		intensity	1		// optional: image value of the brightest direction, (0,64]
		candela		1200	// optional: ... or of a direction this many candela bright
		rotate		90		// optional: degrees about the luminaire's vertical axis, [-360,360]
	}
	lightFalloffImage	makeintensity( lights/squarelight1a )
	{
		forceHighQuality
		map			lights/squarelight1
		colored
		zeroClamp
	}
}
```

- The rest of the material is an ordinary light material. Its falloff image, stage
  conditions and stage colours still apply. The profile takes the place of the
  stage's `map` and of its texture matrix (`rotate`, `scroll`, `scale`). That `map`
  is what the light shows when the profile cannot be used, so choose one that suits
  the light.
- **Brightness.** By default the brightest direction has the value 1, so the light
  is as bright as `_color` says, whatever the lamp's rating. With `candela n` a
  direction of `n` candela has the value 1, which lets several luminaires keep their
  true relative brightness. `intensity` multiplies either. Values above 1 are cut
  off: the image holds eight linear bits per texel.
- **Orientation.** A point light hangs its luminaire along the light's own -Z
  (vertical angle 0), with horizontal angle 0 along its +X and 90 along its +Y. The
  light's `rotation` or `angles` turn it. A projected light points its luminaire at
  the middle of its projection, with horizontal angle 0 to the right of the image.
- **Falloff.** A point light's falloff runs with the distance from the light's
  centre inside its radii, so a profiled point light lights an ellipsoid, not the
  box of a classic one. The profile is centred on the light's origin;
  `light_center` moves only the point that shading and shadows start from, as
  before.
- Fog lights, blend lights, ambient lights and parallel lights have no luminaire.
  They ignore the block and keep their own images.

`listLightProfiles` prints every file read, what was found in it and the images in
use. `reloadLightProfiles` reads the files again after an edit. In the level
editor (`editorExperimental`) a selected light with a profile shows its
distribution as a wireframe in the 3D view.

## Files that are accepted

`LightProfileCore.h` is a clean-room parser written from the published format. It
reads files without an identification line (LM-63-1986) and those marked
`IESNA91`, `IESNA:LM-63-1995` and `IESNA:LM-63-2002`, with `TILT=NONE` or
`TILT=INCLUDE`.

| Property | Handling |
| --- | --- |
| Photometric type C | Supported |
| Types A and B | Declined by name |
| Symmetry | One horizontal angle; 0 to 90; 0 to 180; 90 to 270; a full turn |
| Multiplier and ballast factor | Applied. The ballast-lamp photometric factor of 1986 and 1991 files is applied too; the later revisions reserve that field |
| Tilt table | Read and checked, not applied: it describes a tilted lamp, and the game has none |
| `TILT=<file>` | Declined: a second file is not followed |
| Units | Feet or metres, used only to report the luminous opening |

A file is refused, with the reason on the console, when a count is out of bounds, a
number is missing, malformed, not finite or negative, an angle list is unsorted or
does not span one of the ranges above, the table is truncated or followed by more
numbers, or no direction gives any light. No allocation happens before the counts
have been checked against the text that is left. Limits: 4 MiB of text, 1,801
vertical and 721 horizontal angles, 262,144 candela values.

## The two images

Both are 256 x 256, linear, uncompressed, with no mip levels, and made by bilinear
interpolation of candela in angle.

**Projected.** Texel (s, t) holds the intensity along the ray that the light's own
S, T and Q planes send through it. It is an ordinary projection image. Shadow maps,
light culling and every shader treat it as they do a stage image.

**By direction.** Column and row are the horizontal and vertical angle *in the
light's unit box*, `box = 2 * ( S / Q, T / Q, F ) - 1`, which every lighting shader
can form from what it already has. The baker turns box directions into light space
with the light's radii, so unequal radii do not bend the distribution. The first
and last columns are the same direction, so a clamped bilinear lookup crosses the
seam without a step.

```
radius  = length( box )                             // unlit at 1 and beyond
falloff = lightFalloffImage( 0.5 + 0.5 * radius )
image   = profile( atan( box.y, box.x ) / 2pi + 0.5, atan( length( box.xy ), -box.z ) / pi )
```

`light_profile_contract.py` compares the seven written copies of this lookup with
the core's constants.

## Where it is drawn

`R_SetLightDefViewLight` resolves a light's image once per view light
(`viewLight_t::profileImage`, `profileByDirection`). Lights beyond the view that
only ray tracing needs are resolved in `RayTracingScene.cpp`.

| Path | Projected | Point |
| --- | --- | --- |
| Classic OpenGL and Vulkan interactions, stencil and shadow-mapped | Yes | Yes |
| Authored PBR surfaces, both backends | Yes | Yes |
| OpenGL modern executor, light image atlas, clustered forward and deferred | Yes | Yes |
| Vulkan clustered Forward+ with bindless light images | Yes | Yes |
| Volumetric lighting, both backends | Yes | Yes |
| `r_rayTracing` 1 and 2 | Yes | Yes |
| Shared classic interaction domain | Yes | Declined; the classic path draws the light |
| OpenGL surfaces with an authored light program or packed GPU-posed MD5R geometry | Yes | Keep the authored image |
| OpenGL ES, and Apple's OpenGL 2.1 | Declined by name; the light keeps its own image | Same |

Raster smoke, the emissive fill lights and the other approximations that take only a
light's colour and reach ignore its image, whether that comes from a profile or not.

The OpenGL modern executor looks a point light's profile up in programs of its own.
They are built behind the loading screen of a level with such a light, or for the
first frame that shows one that a script adds later. A driver may take most of a
minute over them once; the program cache keeps them after that. The lookup is not a
branch of the ordinary programs, so every frame without such a light draws with
programs compiled from the text they always had. A classic surface under several
lights is drawn in a single pass over the lights with planes; a point light with a
profile goes to the accumulator beside it.

## Cache, memory and rules

- Files are read through the game's file system only. Under a pure server's lock or
  `fs_restrict 1` a loose `.ies` file is not found, like any other loose file, and
  the light keeps its own image. A PK4 holding one is pure like any other. Every
  file is read again at each level load, so nothing read earlier outlives a lock.
- Images are keyed on the hash of the file's contents, the options and the light's
  shape. Its position, orientation and colour are not part of the key, so lights of
  one kind share one image. A moving light bakes nothing. A light whose radius or
  projection a script changes every frame does bake an image every frame it is seen.
- 64 images (16 MiB of video memory at most) and 256 files. Past either limit a light
  keeps its own image and one warning is printed. A level may hold more kinds of light
  than there are images: one not seen for four frames, which no frame still in flight
  can draw, is given to a light that comes into view.
- The candela tables of all files together stay within 2 Mi values (16 MiB). A table
  dropped for that is read again when another shape of light needs it.
  `listLightProfiles` prints how much of each limit is in use.
- `r_lightProfiles 0` draws every light with its own image, live. The default is 1,
  as for `r_pbrMaterials`: only content that asks for a profile is affected.

## Checks

| Check | What it covers |
| --- | --- |
| `openq4-light-profile-core` | Parser, folding, bakers, lookup and 20,000 mutated files; also under Clang ASan and UBSan |
| `light_profile_reference.py --native <test>` | Baked images against an independent Python implementation, for each symmetry |
| `light_profile_contract.py` | Lookup copies, light flags, the one reader and the cache limits |
| `renderer_light_profiles.py --mode <mode>-reuse` | 70 kinds of light and ten large files in one level: images given to other lights and made again, the same pictures after that, and the table limit. On the OpenGL modern path a few pixels may move by one level, since the image gets another cell of the atlas |
| `rendererLightProfileSelfTest` | The material keyword, in the running engine |
| `renderer_light_profiles.py` | Rooms whose walls are predicted from the file: both backends, stencil and shadow maps, the shared interaction stream, clustered, ray traced, PBR, mirror, turned lamps, a wall that belongs to a turned entity, haze, side by side stereo, restarts, reloads, map changes, restricted files, a client of a real pure server and the editor's wireframe |
| `renderer_light_profiles.py --stock` | Stock maps against a runtime built without the feature: every picture, in each lighting path and after switching the feature off live, must be one the older runtime draws, bit for bit |

The rooms leave two things out. A physically based wall is held to the correlation
with its prediction rather than to every pixel, because the prediction has no
specular highlight. The mirror room is not judged on the OpenGL modern visible path,
which draws mirror surfaces black with any light.

The test files in `tools/tests/data/light_profiles/` are synthetic. No
manufacturer's data is included.
