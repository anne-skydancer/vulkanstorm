<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Slang in the OpenGL 4.6 renderer

The viewer loads generated GLSL 460 and the platform driver links it. The
offline build owns translation, validation and the small C++17 program table.
There is no compiler, JSON parser, SPIR-V loader or reflection step on the
frame path. A normal viewer build uses the checked-in outputs.

## What runs today

| Family | Viewer path | Inputs and output |
| --- | --- | --- |
| Screen | Colour copy, copy with depth, glow combine and FXAA input | One shared clip-space vertex stage. Each fragment has one or two sampled images and one RGBA output. Only the depth copy writes depth. |
| Lamp | Existing proxy caster, resolve and helpers in the GLSL lighting receivers | A 64-byte settings block at 0, multisample array at 12 and unsigned receiver array at 23. The 512 × 512 interior, eight coverage samples and four gathers are unchanged. |
| World | Offline static geometry comparison only | Projection at 4, draw records at 5, vertex position at location 0. Writes a flat integer tag to R32UI and uses raster depth. |

The screen loader in `indra/newview/llviewershadermgr.cpp` uses the generated
`llslangscreen.inl` table on shader creation and reload. The viewer can remap
texture channels. It must find the expected position location, the correct
active sampler count and distinct valid channels. The single-colour copy also
requires unit zero for downsampling. If admission fails, it restores the
original shader level, both original interface stages and the depth permutation
where applicable. The two glow fragments preserve four-channel addition and
the existing FXAA input weights (0.299, 0.587, 0.144). FXAA itself is unchanged.

Lamp specialization remains in `scripts/shaders/lamps.py`. Two validation
fragments exercise functions incorporated into the GLSL receivers. The shared
build reproduces the previous caster, receiver and point-light artifacts.
The legacy sun cascades and the existing PBR, transparency and cloud shader
sources stay in their current paths.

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
The full build checks all 13 stages, seven GLSL program links and ten viewer
artifacts. CI also tests intentionally invalid contracts. The November work
contributed the practices of a pinned download, regeneration checks, licence
checks, shared position tests and paired GPU comparisons. The program table,
binding policy and viewer integration follow the current renderer.

OpenGL source uses GLSL 460. `opengl4.5` is the OpenGL SPIR-V environment
name accepted by the validator. The Vulkan check targets Vulkan 1.2. Most
stages use Slang's SPIR-V emitter. The pinned emitter loses the invariant
decoration on the world vertex stage, so the build compiles that stage
through the same GLSL with Vulkan semantics and checks the result.
Vulkan execution, clip-space and viewport conventions, descriptor allocation,
render-pass formats and synchronization still require a Vulkan backend.

## GPU verification

The Windows comparisons need OpenGL 4.6 core and NumPy. They run outside
the viewer. The world test uses the outputs of the first command above.

```text
python scripts/perf/slang_copy.py
python scripts/perf/slang_post.py
python scripts/perf/lamp_shadows.py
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

Before replacing any visible world pass, compare its actual material
outputs and depth, including alpha and rigged variants where applicable.
Check the full scene in motion and measure frame cost on the integrated
viewer. These offscreen comparisons cover one driver and do not establish
crowded-scene performance or cross-vendor parity.
