<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# 58. When to replace stochastic alpha or shadows

Keep a clean-room replacement available for either subsystem independently. The [transparent submission comparison](56-transparent-geometry.md) tests whether the two draw calls produce identical samples. The [surface motion results](57-surface-motion.md) justify a different history test for moving surfaces. The existing three coverage passes and shadow filter remain useful controls.

## Where the memory goes

The [main-view allocation](../../indra/newview/pipeline.cpp) uses actual render dimensions. With temporal filtering, nominal storage is 168 × width × height bytes plus the R8 mask rounded up to four bytes and the shared 88 KiB mask table. For each pixel the eight samples take 128 bytes (RGBA16F, RG16F and D24 charged as 32 bits). Current colour, auxiliary data and mask take 17 bytes. Both [history pairs](../../indra/newview/llstochastichistory.cpp) together take 24. Without temporal processing only the 128 bytes and shared table remain. These counts exclude existing deferred and screen targets. M5 borrows the measurement targets.

| Render size | Current temporal targets | Extra for the Chapter 57 reference |
| --- | ---: | ---: |
| 1920 × 1080 | 334.2 MiB | 142.4 MiB |
| 2560 × 1350 | 557.0 MiB | 237.3 MiB |
| 3840 × 2160 | 1,336.8 MiB | 569.5 MiB |

The table excludes the shared mask table. These are storage calculations. Physical memory residency and bandwidth must be measured independently.

For the [direct sparse local shadow path](../../indra/newview/llshadowbacking.h), a fully committed square of width B and S intact direct slabs account for 24 × B² + 12 × 2176² × S bytes. Quarantined or partially released slabs need the actual per-plane counter. The [page table](../../indra/newview/llshadowpagetable.h) packs sixteen guarded 544 × 544 slots per slab. The usable face stays 512 × 512. A point light requires six faces together, about 20.32 MiB at full packing. Projector cells share the pool. Repacking requires both sets in the square. One 8192 square accounts for 1,536 MiB even before sparse slabs.

The [previous resident run](evidence/resident-profile.json) recorded 4,849,336,320 bytes at 57 slabs. That is 4.52 GiB of fixed-map payload in that session. The [avatar raster scratch](../../indra/newview/llproxypass.h) is 544² × (8 × 4 + 6 × 4) bytes, 15.8 MiB shared across lights and avatars, plus geometry and settings buffers. Four reads add no image allocations. These figures exclude the sun cascades and the rest of the viewer. Do not combine independent session peaks into a single claimed VRAM measurement.

## The experiments that can change the decision

1. **Transparency.** Compare full-size targets with bounded storage for tiles touched by transparent geometry. Measure sparse glass, dense foliage, hair and a full-screen layer. The current mask arrives after the multisample reads, too late to avoid that allocation. Include an explicit dense case and preserve the original order, eight samples, depth spread, rank, primitive identity and corrected glow. Glow still consumes multisample colours after measurement. Validate a resolved glow contribution before attempting earlier reuse. A change to four samples already increased grain in [Chapter 55](55-transparent-edges.md).
2. **History.** Retain the previous displayed transform and palette. Compare conservative motion bounds from blending with integer atomics on a storage buffer. [Request votes](proof/point_feedback.slang) and [layer collection](proof/page_builder.slang) demonstrate 32-bit integer atomic operations in fragment shaders. No compute pass is required to issue those operations. Check early depth rejection before any storage side effect, precision at half-pixel motion, memory barriers, and contention when many surfaces overlap. An atomic operation on one word does not publish an entire record. Use current colour on missing or ambiguous history. Measure both grain and loss of detail.
3. **Shadows.** Measure occupancy, repacks, commitments, redraw reasons and eviction pressure separately for the dense square, direct slabs and proxy scratch. Simulate smaller repack capacity and on-demand backing on the same captured light sequence. At equal sparse occupancy a 4096 square would release 1,152 MiB versus 8192. Additional slabs or redraws can consume that saving. Never drop a lamp's shadow to claim a saving. Retain the 512² face, eight samples, four reads, current-pose self-shadowing and complete solid depth on tint overflow. Compare the entire avatar, moving receivers, intersecting transparent sheets, cloud shading and projector edges. Keep Legacy as an independent control.

For each contender report CPU and GPU intervals separately, full frame median and p95, movement below 25 FPS, standing time against 16.67 ms, peak committed bytes, measured residency and evictions. Use the same input sequence for comparisons and an independent venue walk for acceptance. A persistent correctness failure that the representation cannot express justifies replacement on its own. Otherwise pursue a full replacement if the minimum correct working set cannot coexist with the rest of the viewer or mandatory work cannot fit the frame budget after removing redundant submissions. Keep the current viewer available until the candidate clears those checks.
