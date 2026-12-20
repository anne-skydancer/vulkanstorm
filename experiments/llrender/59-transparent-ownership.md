<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 59. Transparent geometry storage, material values and skin palettes

Run **`build-vc180-m1/newview/M5Owned/RelWithDebInfo/vulkanstorm-m5-lod.exe`** directly. [M5Transparent](56-transparent-geometry.md) remains the separate control. Both use the same staged assets. The new executable selects this path itself.

## Ownership in one live draw

[LLDrawPoolAlpha](../../indra/newview/lldrawpoolalpha.cpp) still chooses the program, blend state, rank, camera and draw order. M5 takes responsibility for the following inputs on ordinary main-view stochastic draws. Total transmittance, stochastic depth and colour accumulation consume the same ordered records.

* **Mesh.** The viewer finishes its pending uploads first. [LLVertexBuffer](../../indra/llrender/llvertexbuffer.cpp) publishes a unique revision on demand and invalidates it on storage changes, clone, direct writes and mapped uploads. A GL name or a reused object address cannot identify an immutable mesh. Direct writes can bypass the CPU mirror. [OwnedAlpha](gl46/alpha_owned.h) copies the published GPU buffers once per resident revision into an immutable allocation with an aligned index stream. It builds its own vertex arrays for the active attribute masks, adjusts the first index, draws from those names and restores the viewer VAO. [The command](core/alpha_owned.h) keeps element indices distinct from byte offsets.
* **Material.** The [packet](core/alpha_material.h) holds the effective classic specular colour, environment and brightness or glTF minimum alpha, roughness, metallic, emissive colour and four packed UV transforms. glTF base colour remains in the vertex stream. [The writer](../../indra/newview/render_extract/m5_material.h) preserves uniform order around texture binds and only marks a complete packet after all required writes. The [adapter](../../indra/newview/render_extract/m5_alpha.cpp) also copies the applied texture animation matrix. It sets the integer depth seed directly after invalidating the viewer's float cache so distinct 32-bit seeds cannot collapse to one float. The viewer still owns shared programs, uniform caching, image content and the original pose evaluation.
* **Pose.** The renderer copies each current packed palette into a coherent storage buffer and checks the bytes before reuse within the same display. A pose change appends a fresh range. No range is reused across displays without checking its completion serial. A busy or full slot takes the current uniform path. The borrowed indexed binding is restored before viewer palette work, including interleaved glow. The shaders and the joint packing convention are unchanged.

The geometry cache holds at most 4,096 revisions and 128 MiB of buffer payload, plus three 2 MiB palette slots. The limits exclude the viewer's source buffers, driver objects and CPU bookkeeping. Completed revisions age out after 120 displays, up to 32 at ordinary display entry. Pressure can reclaim older completed revisions earlier. The cache declines admission if it cannot recover enough safe space. Submission can fall back to the original draw only before issue. The display waits for its last receipt at shutdown.

The next optimization is to publish eligible immutable geometry directly into the renderer and remove the duplicate source allocation and redundant viewer setup. Keep the release and lifetime rules explicit. Residual and custom blends, glow, the separate glTF scene, auxiliary views and private replays stay on their original routes. No interleaved draws were reordered or combined.

## Live result

The [closed home session](evidence/m5-owned-world.json) accepted 14,920 frames. The 286,068 commands per phase produced **858,204 M5 draws**, 468,498 rigid and 389,706 rigged. Geometry declined zero times. The viewer handled 10,566 residual draws. All 17 commands needing a fallback image had one. There were no unresolved texture bindings.

| Measurement | Result |
| --- | ---: |
| Mesh copies / resident hits | 1,024 / 857,180 |
| Peak M5 mesh payload / total copied | 17,839,216 / 35,429,094 bytes |
| VAOs created / revisions evicted before shutdown | 1,690 / 1,014 |
| Pose uploads / same-display reuses | 86,600 / 303,106 |
| Palette bytes written over the session | 217,545,216 |
| Busy slots / full slots / uniform fallbacks | 0 / 0 / 0 |
| Basic / legacy material / glTF blend draws | 539,049 / 319,107 / 48 |
| Animated texture draws / nonzero first indices | 6,123 / 168,153 |

All 96 sampled owned VAO checks, 48 palette binding and offset checks and 96 active scalar material checks matched. These are bounded samples. There were only 48 glTF blend draws, and the sample does not establish per-family coverage. All live indices were 16-bit. The [appearance report](evidence/m5-owned-appearance-world.json) found no empty self update. The existing solid sun checks found zero different pixels in 232 covered comparisons over all four cascades. They cover selected solid geometry, not every world pixel or the final cloud-shaded lighting.

The [14-second Tracy capture](evidence/m5-owned-profile.json) contained 1,859 complete CPU frames and 1,858 complete stochastic GPU sequences. CPU frames averaged 7.566 ms with an 11.286 ms p95. The sum of the five outer stochastic GPU zones averaged 1.080 ms with a 1.593 ms p95. CPU and GPU overlap. This was one home session with a changing workload. It establishes neither a speedup nor a crowded-venue frame rate.

## Checks and boundaries

* The [WGL fixture](proof/alpha_owned_test.cpp) compared 384 rendered pixels across six draws. It covers both index widths, nonzero offsets, packed attribute formats, mesh revision changes, pose mutation, pressure, ring wrap, busy slots, wrong context and shutdown. [Material controls](proof/alpha_material_test.cpp) check exact packet values and host call order, including incomplete and duplicate writes.
* The [viewer receipt](evidence/m5-owned-viewer.json) pins the build and runtime. It covers the signed-out record probe, CPU and GL contracts, cold and cached starts, Legacy and resize. Three signed-out comparisons with the preceding stage found changes confined to the caret and embedded page. No production shader changed. The [motion atomics experiment](60-motion-atomics.md) runs separately.
* In the configured Windows checkout, the actions for `python -B experiments/llrender/proof/m5_core.py --owned` are `stage`, `build`, `contracts`, `probe`, `shadow-modes`, `smoke` and `record`. [The session validator](proof/owned_handoff.py) checks a closed instrumented log with `--world <private-log> --record`. Keep the raw log and Tracy capture local. The aggregate contains hashes and counts.

The [stochastic suite](../../scripts/perf/test_alpha_stochastic.py) passed 88 cases. The [transparent depth history](proof/alpha_history_edge.py) matched its Slang controls. The [cloud edge check](proof/cloud_edge.py) found no mask error over 2,484 synthetic frames.

An in-world pixel equivalence test on complex overlapping glass and hair remains open. Production material program ownership and unrestricted replay across texture changes are outside this handoff.
