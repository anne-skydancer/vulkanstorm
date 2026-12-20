<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 39 · Stored meshes against the November corpus

[Plan](36-mesh-store-plan.md) · [Generated arithmetic checks](37-mesh-vertex.md) · [Results](evidence/mesh-store.json) · [Runner](proof/mesh_vertex/store_probe.py)

**The offline store accepts all 2,000 sampled faces directly from the viewer
decoder.** Two contexts each drew every face by vertex
pulling and by two-instance indexed draws, with both main and shadow positions
routed through `gl_Position`. Each route matched the precise reference bit for
bit. The decoder now repairs 101 undefined tangent directions in this
sample. Both the reference and the store receive the same unmodified decode.
The viewer still draws its own geometry.

## What ran

[The native sampler](proof/mesh_vertex/real_faces.cpp) scanned the private
November corpus in sorted file order. Its 10,500 assets had 36,694 blocks
and 125,024 face slots. Excluding 323 physics slots and 30,082 empty render
slots left 94,619 eligible faces. A partial Fisher–Yates shuffle with seed
20261120 sampled without replacement. Multiple complete scans reproduced the
same decoded bytes and identities. The [reader](proof/mesh_vertex/real_faces.py)
checks the digest on every run. Only aggregates and hashes leave fixture
scratch.

The sample spans 1,746 assets and all four render LODs, with 420, 470, 448
and 662 faces from lowest to highest. It contains 1,364 weighted faces,
1,086,699 vertices and 4,822,194 original indices. The largest face has
37,063 vertices. Even the face with one vertex and three coincident indices
is included. Every vertex appeared in the original index order. No extra
indices were needed.

| Per context | Generated | November |
|---|---:|---:|
| Placement rows | 3,660 | 4,000 |
| Stored slices | 630 | 2,000 |
| Reuse hits | 3,030 | 2,000 |
| Occupied stream bytes | 1,833,108 | 115,286,916 |
| Indexed points per route | 322,416 | 9,644,388 |
| Float components per route | 18,055,296 | 540,085,728 |
| Unequal CPU vertices or indices | 0 | 0 |
| Unequal GPU components on each of four routes | 0 | 0 |
| Changed components when deliberately misrouting one placement, per path | 792 | 18 |

Generated cases cross all 16 LLVolume faces with six placements and 19
looks. The unrigged assets stay resident across moves and edits. The rigged
fixtures have a different synthetic bind shape per case. Six additional
32-bit index cases exercise 255, 256 and 257 vertices on static and weighted
geometry. Each real face uses one deterministic look and two placements. Both
use its actual geometry and packed weights. Materials, cameras, bind shapes
and the 110-joint pose are test inputs. Paired rigged placements share their
bind and palette and vary their appearance. This does not measure live outfit
or material prevalence.

### Generated tangent repair

The original decoder at `78b3c3a31ec` produced 101 nonfinite tangent
directions on 29 faces, including four weighted faces. Those directions
were used by 131 indices. An instrumented decode traced the fault to zero
directions entering reciprocal square root normalization. A fresh rebuild
of that decoder reproduced the pinned sample byte for byte. Both pinned
face writers propagate all 101 defects under an identity transform. The
strict store rejects all 29 raw faces and publishes no geometry.

[LLVolumeFace::cacheOptimize](../../indra/llmath/llvolume.cpp) now checks the
squared length after scaling generated MikkTSpace tangents. Ordinary lengths
keep the same SIMD normalization. For zero, subnormal or nonfinite squared
length, the decoder crosses the least-aligned coordinate axis with the
decoded normal and normalizes that vector. Ties use XYZ order. If the
normal cannot define a plane, the direction defaults to X and the normal
remains subject to independent validation. The caller restores handedness
in both paths.

The [reader](proof/mesh_vertex/real_faces.py) checks the fresh production
decode against an independent NumPy prediction for each repaired direction.
All 101 match byte for byte, are unit length and are perpendicular to their
normals within 0.000001. All remaining serialized data are unchanged,
including every valid tangent and all handedness signs (34 negative and
67 positive among the repairs). The comparison never patches the submitted
vertices. Normal-mapped highlights still need a live visual check.

692 packed joint lanes have ordinals of 110 or greater, up to 138. Both
shader implementations already clamp at 109 for the test palette. The
comparison preserves the source bytes. It does not establish that the live
skin remap is correct.

### Arithmetic and ordering

The CPU side executes both pinned full-rebuild face writers under MSVC
`/fp:precise` and AVX2. The GPU reference uses the pinned skin arithmetic.
The first context routes the split main transform through the position
output. The second uses the Firestorm 7.2.5 reference, with the combined
position on static meshes. Both record both columns. The comparison restores
the column order before checking all 14 vec4s, including current clip,
shadow clip, combined clip and pre-projection attributes.

**The two main transforms differ at 2,574,786 indexed points in the real
comparison.** Keep the fixed split position. The combined column exists for
comparison only. Enforce the [same arithmetic across depth-sharing passes](37-mesh-vertex.md#why-the-passes-must-change-together).
Legacy bump still uses private UV1. Rigged planar projection retains original
position and normal before the one-time bind transform.

The [Slang entries](proof/mesh_vertex/stored.slang) share one vertex
calculation. The [driver](proof/mesh_vertex/stored_driver.py) verifies
locations, precision, invariant position and the [C++ layouts](core/mesh_records.h)
against compiled OpenGL and Vulkan SPIR-V, then links the GLSL 460 on the
driver. Placement, look and camera indices have independent permutations.
The uploader gathers two RGBA8 attributes in draw order so hardware performs
the same byte conversion. A deliberately redirected instance must match its
partner in every lane and leave every other output alone.

The primary routing rule selects pulling below 256 vertices (1,633 real
faces) and instancing at or above 256 (367 faces). Both paths also draw the
other population. This is a correctness comparison. It does not establish
the fastest threshold.

## Ownership and memory

The [store](core/mesh_store.h) uses one display owner and an ordered reader
timeline. Asset, LOD, face and stream schema select a revision. The test also
compares source bytes on hits. New revisions publish only after all copies
succeed. Pressure or a failed copy leaves the old revision usable.
Retirement rejects stale handles immediately and defers address reuse until
the final reader completes.

The GL proof allocates immutable 16 MiB buffer pages per stream. Slice
occupancy in the table excludes reserved space, CPU verification copies,
feedback and transient records. Static data uses named subdata uploads.
The four page sets for the real sample were populated once. All subsequent
draws used the same geometry. Offsets use the packed GL stride even where
a one-row source view retains the stride of a larger parent structure.

The existing three-slot [upload ring](gl46/upload_ring.h) carries records,
private UVs and indirect commands, first coherent and then explicitly
flushed. Each context completed 408 fenced submissions including the
negative controls. The harness deliberately blocks for feedback. Holding
the reported timeline one serial behind kept every retiring range alive.
Advancing it drained each store to zero occupied bytes, handles and pages.
The [independent allocator test](proof/mesh_store_test.cpp) also passed
32,768 operations on tiny pages under MSVC and MinGW. Its address mirror
checked overlap during 8,506 uploads and 18,956 pressure denials.

## Reproduce and qualify

Build the M1 RelWithDebInfo `llmath` target, then run
`experiments\llrender\proof\mesh_vertex\store_probe.cmd --refresh` from the
repository root. This rescans the private `.fixture-tmp/mesh-decode-corpus`
using the linked viewer library. The old sample stays separate and a
missing raw control is rebuilt from its pinned decoder. Omitting `--refresh`
allows reuse of both digest-checked samples. Add `--record` to write the
report after both contexts agree. The runner
uses the [part 1 toolchain](37-mesh-vertex.md#reproduce) and fixture scratch.
The combined diagnostic vertex program checks for ten vertex storage blocks
and bindings. The RTX 5070 Ti with driver 621.47 exposed 16 and 96 respectively.
That diagnostic requirement is local to this proof.

No scene was rasterized. Linux, native AMD GL, per-pixel coverage and
performance remain unqualified. The [record collector](41-live-records.md)
compares a change journal with an independent sweep of live objects while
the existing renderer still draws. Include edit, removal, attachment,
teleport and LOD changes. Guard whole-avatar continuity and shader pins
before moving any depth-writing pass.
