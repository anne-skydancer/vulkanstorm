<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Slang in the OpenGL 4.6 renderer

The viewer loads generated GLSL 460 and the platform driver links it. The
offline build owns translation, validation and the small C++17 program table.
There is no compiler, JSON parser, SPIR-V loader or reflection step on the
frame path. A normal viewer build uses the checked-in outputs.

## What runs today

The [migration ledger](slang-migration.md) lists the current producers,
the original libraries still preloaded, and the fallback programs. The
table below describes the data contracts used by the viewer.

| Family | Viewer path | Inputs and output |
| --- | --- | --- |
| Screen | Colour copy, copy with depth, glow combine and FXAA input | One shared clip-space vertex stage. Each fragment has one or two sampled images and one RGBA output. Only the depth copy writes depth. |
| Lamp | Existing proxy caster, resolve and helpers in the GLSL lighting receivers | A 64-byte settings block at 0, multisample array at 12 and unsigned receiver array at 23. The 512 × 512 interior, eight coverage samples and four gathers are unchanged. |
| Ordered lights | Point and projector instances, including full-screen projectors | Up to eight 44-vec4 entries. A physical posed face belongs to one light until the packet has drawn. |
| Coloured lamp shadows | Fixed world blend casters in the local shadow draw | A depth-indexed transmission store at SSBO 6. The solid map remains authoritative. |
| Transparent motion | Main stochastic opacity and history blend | Per-pixel displacement bounds and coverage identity, with previous opaque depth. The sort order, eight samples and draw batches stay intact. |
| Fixed lamp positions | Solid, tree, mask and PBR vertex layouts | Separate model-view and projection matrices, with existing fragment programs and texture helpers. |
| World materials | Deferred PBR, legacy, diffuse, cutout, bump and eye fragments | Three or four G-buffer targets with generated static and rigged vertex stages. |
| World position | Offline static geometry comparison only | Projection at 4, draw records at 5, vertex position at location 0. Writes a flat integer tag to R32UI and uses raster depth. |

The screen loader in `indra/newview/llviewershadermgr.cpp` uses the generated
`llslangscreen.inl` table on shader creation and reload. The viewer can remap
texture channels. It must find the expected position location, the correct
active sampler count and distinct valid channels. The single-colour copy also
requires unit zero for downsampling. If admission fails, it restores the
original shader level, both original interface stages and the depth permutation
where applicable. The two glow fragments preserve four-channel addition and
the existing FXAA input weights (0.299, 0.587, 0.144). FXAA, SMAA and CAS
use the generated post-processing routes.

Lamp specialization starts in `scripts/shaders/lamps.py`. Slang supplies
the packet, scalar, transmission and directional code. The loader chooses
linked helpers and stages using the generated class and permutation tables.

## Stochastic transparency measurement

The main display uses `post/alphaMeasure.slang` to produce the temporal
blend's inputs. The build emits `llslangmeasure.inl` with a procedural
triangle and an eight-sample fragment program. The three multisample
inputs are accumulation, transmission and stochastic depth. The last
input is single-sample opaque depth. The program writes current colour,
grain and depth information, and a draw mask into the existing targets.
The optional motion program specializes the history blend. The glow
composite is unchanged.

The pipeline prepares the program when history allocation succeeds.
Program admission checks all four sampler bindings and the three output
locations. The pass borrows four texture targets and samplers, the VAO
and program, then restores them before the temporal blend. Restoring an
empty binding clears only its original target. The pipeline releases its
program and VAO on the display context. Neither survives context loss.

Only the outer display can use this producer. Nested views, unavailable
programs or missing input names select the existing measurement shader
before drawing. The sorted path and sample count are unchanged.

### Transparent surface motion and hair

The optional motion program adds atomic min/max displacement and coverage
identity to the existing opacity draw. It keeps two bounded CPU frames of
draw identities, matrices, material runs and palettes. Every member of a
batch must match. A shader image barrier separates opacity writes from
history reads. Image units 1–4 carry two R32UI displacement ranges and
two generations of R32UI identity. Previous D24 adds a conservative four
bytes per pixel, for 20 bytes per pixel total, capped at 3840 × 2160 pixels.

The blend tests the footprint of the actual Catmull-Rom taps. A fractional
tap must have nearby current coverage with matching motion and depth.
An invalid pose, changed identity, occlusion or newly exposed region takes
the current measurement. Missing program support, a failed allocation or
an unsupported family retains the original resolve for the display.

## Stochastic sun and moon shadows

The directional fit uses the configured split exponent. For a 0.25 m near
plane, a 256 m far limit, exponent 3 and a 2576-wide map, the first split
moves from 30.60 m to 5.31 m. The projected texel width falls from 31.07 mm
to 5.24 mm. The transition to the second cascade also moves closer.
There are still four maps of the same size.

The shared directional GLSL receiver interpolates depth comparisons
linearly and retains the full receiver-plane gradient. Eight rays have
a minimum spread for small light discs and a one-texel contact filter,
both bounded by the caster footprint. When the physical disc projects
to a radius of at most 0.75 texels over the march, the eight samples
form four opposite pairs fixed to the cascade axes. Between 0.75 and
1.25 texels, the probability of choosing the rotating Vogel spiral
rises smoothly to one. Each pixel still evaluates just one pattern.
Clouds still modulate sunlight.
The Legacy fit and the local lamp filters are separate.

The cascade fit test checks the split and map pitch. On Windows,
`python scripts/tests/directional_near_gl.py` compares five positions of a
full silhouette with supersampled coverage. It also checks four bare
slopes, variation across the pattern transition and a two-texel strip
that must remain shadowed. `python scripts/perf/bench_shadow_stochastic.py` checks
the projector atlas directly because the sun pass leaves its former
projector channels fully lit.

## Local shadows

The fixed pass excludes the wearer, attachments and animated linksets
when the moving layer owns those casters. This applies to bridge traversal,
draw records, avatar pools, native glTF assets and LOD pins. The proxy uses
the current wearer visibility and pose. The sun and the detailed fallback
keep their existing caster selection.

The four new vertices use `world/localShadow.slang` and the shared position
module. A 128-byte binding at 4 carries the model-view columns then the
projection columns in validation. The viewer adapter reads the same columns
from the two existing matrix uniforms. Both optimized SPIR-V targets and
the four adapted sources must retain two dependent matrix-vector products
with `NoContraction` and invariant output. Six local programs share these
layouts. A link failure retains the standard set as a unit. Native glTF
assets already use a split projection with their own node transforms.

Wide proxy projectors render individual cells within the existing frame
budget. The sampled atlas holds the previous complete grid until all
changed cells share one captured projection. A cold or undersized allocation
must complete before use. The finishing cell accounts for up to 16 copies.
Continuous caster changes can postpone publication. Each projector uses
one texel pitch across its cells, including during incremental resizing.
The wearer's bounds take priority for additional detail with a one-second
hold, followed by other avatars. The extra allocation is limited to spare
space within one quarter of the atlas. The precision path derives both the
lookup matrix and emitter position from the same camera-relative transform.

The point pool admits complete cubes. A lamp outside the current deferred
list can keep its pages within the drop range while capacity is available.
It still receives invalidations. Only selected lamps can render or sample
those pages, and current demand displaces idle pages first.

### Lamp packets and point faces

The OpenGL 4.6 path admits the point, projector and full-screen projector
programs together. It falls back to scalar programs if validation fails.
A packet ends on a shader, topology or projected-image change, or at eight
lights. Six scratch layers still serve the entire display. Each prefix
draws before the next light would overwrite a layer. Light order and the
existing fixed-tile work budgets are unchanged.

The current frustum can exclude posed cube faces when a conservative
bound covers the receiver offset, projection and guards. Unsupported views
keep all six faces. Fixed depth remains complete. The separate native page
allocator in `llpointshadowpages.h` needs complete current receiver demand
before publication. Replay tests exercise it without adding a synchronous
GPU vote or readback to the viewer.

### Multilayer transmission

Only the nonrigged local blend draw records colour, using the same projected
position as solid depth. Masked geometry, opaque depth, the moving proxy
and Legacy keep their original responsibilities. The default local solid
cutoff is 0.95. At lower accepted alpha the fragment records a sheet and
discards its depth output. The classic path decodes the product of texture
and tint from sRGB. PBR decodes the texture before multiplying the linear
base-colour factor. The empirical absorption curve and fade into solid depth
are in `lampTransmission.slang`. Firestorm 7.2.5 supplies no colour oracle.

The heap is 117,448,704 bytes. Each of 2,048 directory entries, including
reserved index zero, owns 4,096 probe masks and 2,048 words of failure bits.
The shared pool contains 4,194,304 four-word hits. A ray has up to 32
candidate addresses. Each hit retains the owner generation, exact local
pixel, full projected depth and RGB10 transmission. A dirty face writes a
fresh generation. The old handle stays live until its solid tile publishes.
Repacking an atlas preserves local coordinates.

The receiver compares solid depth first on each filter tap and subtracts
only the light absorbed before that receiver. Failed allocations conservatively
suppress tint for the corresponding hash group within that face. Solid depth
is independent. Coincident fragments are separate hits. Reliable pairing
of duplicated reverse faces needs logical surface identity and matching
material, geometry and UVs from the mesh producer. Equal depth by itself
does not identify a duplicate.

## Current poses and ordered batches

On eligible Windows programs the skinning helper can read a palette from
storage binding 7. A display owns one of three 2 MiB slices. Busy slices,
unavailable storage and exhausted capacity use the current uniform palette.
The CPU compares current joint bytes before reusing a range. Each draw
run resets its program selector. The outer display borrows storage slot
7 on first use and restores the previous indexed range before fencing.
This option leaves the on-disk object skinning helper unchanged.

Sparse alpha batches require proof of which texture slots each face
uses. Uncertain lists fall back in order. The limits remain 32 alpha
and 64 opaque commands per batch. A clean active unit can skip a repeated
selection while the actual texture is rebound even after a name is recycled.

## World materials and G-buffer

The viewer now pairs generated static and rigged vertex programs with
Slang-generated fragments for the following deferred passes. Each layout
is generated with and without the emissive attachment. The renderer selects
the applicable set on shader load. A rigged draw shares the fragment with
its static counterpart and keeps the existing vertex inputs and joint palette.

| Surface | Fragment layouts per attachment count | Live programs per attachment count |
| --- | ---: | ---: |
| Scene PBR opaque and cutout | 1 | 2 |
| Legacy material, opaque, mask or emissive, with independent normal and specular maps | 12 | 24 |
| Indexed diffuse and indexed mask | 2 | 4 |
| Non-indexed mask with and without vertex colour | 2 | 2 |
| Bump | 1 | 2 |
| Avatar eyes | 1 | 1 |
| Total | 19 | 35 |

The four-target path writes diffuse, specular or ORM, encoded normal and
emissive, in order. The three-target path has no emissive output or PBR
emissive sampler. `world/gbuffer.slang` owns the shared encoding. The
lighting pass still distinguishes PBR (0.67) and atmosphere (0.34) through
the normal target's alpha. Preserve the following distinctions.

* PBR converts base and emissive colours to linear, multiplies base alpha by
  vertex alpha, handles back faces and keeps independent UV transforms.
* Legacy keeps diffuse in sRGB. Its mask uses texture alpha and the half-byte
  bias. A normal map's alpha scales gloss and a specular map's alpha scales
  environment intensity. Mode 3 uses diffuse alpha for emissive brightness.
* Simple cutout, no-colour cutout and bump have different cutoff and tint
  ordering. Indexed triangles use four independent texture slots and the
  existing invalid-index colour. Changing the viewer's indexed texture count
  takes the original path until a corresponding layout exists.

`scripts/shaders/materials.py` describes the interfaces and builds the
`llslanggbuffer.inl` selection table. The portable modules have explicit
locations, texture bindings 0 through 3 as needed, and a material block at
binding 6. The offline OpenGL adapter exposes those fields as the current
viewer's named uniforms and matches its named vertex varyings. It verifies
the entire field list, sampler roles, interpolation, varying locations and
MRT names before writing the GLSL. The viewer keeps the existing uniform
updates and draw order. It needs no new per-draw upload or runtime code
generation. Vulkan block layouts are checked offline and have no live device
binding yet.

The loader checks the linked outputs, material fields, attribute location,
sampler channels and requested shader class, including programs restored
from binary cache. A failed admission restores the original fragment,
level and features. Program stages are released with their GL program.
The shader manager owns the shared helpers through all retries and releases
them on reload and GL teardown. This lets the original program reuse a helper
even when the rejected program was its only previous user.

Separate generated routes cover forward and stochastic materials, HUD,
glTF scene nodes, terrain, water, sky and shadows. The following geometry
comparison still runs offline. It tests object-space submission independently
of the live material migration.

## Source and device contracts

`indra/newview/slang/` contains the source modules. Add an entry point and
its typed stage and link pair to `scripts/shaders/programs.py`. Use module
imports for shared functions and Slang interfaces with static specialization
for interchangeable implementations. Keep screen, lamp and world coordinate
systems separate. A screen triangle already has clip coordinates. A lamp
caster has its own projection. A static world draw supplies eye space via
`IEyePosition` and the shared world function owns projection.

All descriptors use set zero. Binding numbers identify logical shader inputs
within a program. They can be reused by an unrelated program. The validator
checks both compiled targets for locations, interpolation, descriptor type,
access, field offsets, array stride and depth replacement. It rejects early
depth testing for the copy that replaces depth. A screen sampler must also
have the name expected by the viewer's reserved uniform map.

| Static world data | Layout | Lifetime |
| --- | --- | --- |
| Frame, UBO 4 | Four float4 columns, 64 bytes | One projection per view |
| Draws, read-only SSBO 5 | Four model-view columns then one uint4 at byte 64, stride 80 | One entry per submitted draw, stable until its last GPU reader retires |
| Coverage | First lane of the draw key, zero reserved for clear | One winning tag per sample in the comparison |

Each indirect command draws one instance. Its base instance selects the draw
even when the command list is split. Geometry storage, visible materials,
texture slots and skin palettes keep their current viewer owners. These test
records do not replace the live G-buffer layout.

The model-view and projection operations stay separate. The build checks
the generated GLSL for precise intermediates and invariant position. It
then inspects both optimized modules for a homogeneous input with w = 1,
the actual draw index and key lane, the order and source of all eight
columns, two dependent matrix-vector products and an invariant position
write. This guards against the high-altitude floor error. Invariance alone
does not guarantee identical arithmetic across devices. The GPU comparison
remains necessary.

## Generation and CI

Use Python 3.12 or newer, `glslangValidator`, `spirv-val`, `spirv-dis` and
the pinned `slangc`. A C++17 test compiler (clang++ or g++) exercises loader
failure and recovery. The fetcher prints its bin directory and keeps the
verified Windows or Linux x64 toolchain in `.fixture-tmp`. Use
`--archive PATH` for offline installation. Add this directory to the current
shell's PATH, for example on PowerShell with the following command.

```powershell
$env:PATH = (python scripts/shaders/slang_fetch.py) + ";" + $env:PATH
```

The POSIX equivalent is `export PATH="$(python3 scripts/shaders/slang_fetch.py):$PATH"`.
Run the following from the repository root with temporary files under
`.fixture-tmp`. On Linux use `python3` if needed.

```text
python scripts/shaders/build.py --check --emit-dir .fixture-tmp/stages
python -m unittest discover -s scripts/tests -p "test_slang*.py"
```

Omit `--check` to regenerate the viewer outputs. Omit `--emit-dir` to discard
intermediate modules. The existing `generate_slang.py` and
`generate_lamp_shaders.py` commands select the screen and lamp families.
The full build checks 52 dual-target stage variants and 53 viewer artifacts.
It links seven standalone pairs and 70 adapted material pairs with the
original vertex shaders and applicable helpers. CI also tests intentionally invalid contracts. The November work
contributed the practices of a pinned download, regeneration checks, licence
checks, shared position tests and paired GPU comparisons. The program table,
binding policy and viewer integration follow the current renderer.

OpenGL source uses GLSL 460. `opengl4.5` is the OpenGL SPIR-V environment
name accepted by the validator. The Vulkan check targets Vulkan 1.2. Most
stages use Slang's SPIR-V emitter. The pinned emitter loses the invariant
decoration on static position stages, so the build compiles those stages
through the same GLSL with Vulkan semantics and checks the result.
Vulkan execution, clip-space and viewport conventions, descriptor allocation,
render-pass formats and synchronization still require a Vulkan backend.

## GPU verification

The Windows comparisons need OpenGL 4.6 core and NumPy. They run outside
the viewer. The world test uses the outputs of the first command above.

```text
python scripts/perf/slang_copy.py
python scripts/perf/slang_post.py
python scripts/perf/slang_gbuffer.py --negative-controls
python scripts/perf/slang_simple.py
python scripts/perf/lamp_shadows.py
python scripts/tests/alpha_measure_gl.py
python scripts/perf/slang_local_shadow.py
python scripts/tests/point_shadow_gl.py
python scripts/tests/renderer_palette_gl.py
python scripts/perf/slang_world.py --stages .fixture-tmp/stages
python scripts/shadows/check_legacy_shadows.py
```

Firestorm 7.2.5 remains the visual reference for inherited behaviour.
These tests use the approved viewer shaders as the regression reference,
including fixes and lamp features beyond Firestorm. On an RTX 5070 Ti,
driver 621.47, the copy and post tests respectively matched 1,669,056
and 12,322,779 pixels exactly. The lamp test passed 180 draws.
The static PBR comparison matched 5,460 clip positions and 13,762,560
coverage/depth pixel pairs across seven camera angles, two elevations,
two index widths, full and split submissions, D24 and D32F. A precombined
matrix changed 213,708 winners across all 14 high-altitude control cases.

The material comparisons used the original vertex sources, including
the rigged variants where supported, in both HDR and SDR with three
and four attachments. All 584 paired draws matched across 18,685,080
pixels, including D24 depth. Eight deliberate errors were detected on
the expected attachments by the PBR and legacy test. The tests exercise
clipping, cutoffs, tint, winding, texture sampling and MRT packing.
They do not establish crowded-scene performance or cross-vendor parity.
