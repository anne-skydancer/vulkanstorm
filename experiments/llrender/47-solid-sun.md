<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 47 · Solid sun casters on the viewer device

[Design index](README.md) · [Mesh store](39-mesh-store.md) · [Current records](44-current-records.md) · [Viewer evidence](evidence/m5-sun-viewer.json) · [Teleport investigation](48-teleport-lifecycle.md)

**[The signed-in comparison failed](49-sun-parity.md).** M5Sun draws selected solid faces from the new local mesh store into a private depth target. A second target uses the viewer's baked vertices as a control. The existing passes retain every visible shadow, including Legacy, point lights and avatar self-shadowing. The four-read filter, 512 × 512 point maps and existing shader trees are unchanged. The extra draws and measurement work preclude a performance claim.

The staged Tracy build runs directly from **`build-vc180-m1/newview/M5Sun/RelWithDebInfo/vulkanstorm-m5-lod.exe`**. The signed-in [M5Media control](46-media-records.md) remains in its own directory.

## Which vertices enter the comparison

1. Request current placements before culling. After the main stochastic directional pass sorts a cascade, [match its solid draws](../../indra/newview/render_extract/sun_capture.h) to ready, rigid volume faces. Use the vertex buffer, the exact region model pointer and both draw subranges. A merged draw can contain several faces without a usable per-face back pointer.
2. Keep the CPU mirror of the baked XYZ stream and its rebased U16 triangle indices separate from the decoded local positions and face indices. Ignore texture selectors in W and up to three alignment vertices. Reject disagreement in topology, invalid bounds, nonfinite data and conflicting geometry under a shared key. Position-only residency cannot satisfy a material request for full vertex attributes.
3. Before publishing, recheck every sampled owner as a complete unit against the same display and frame tick. A changed owner cancels the comparison. The check borrows no object, draw or mesh pointer across publication. It cannot grant admission to a pending record.
4. Sample one cascade per 120 world displays, rotating through all four. Allow up to 12 attempts and two submissions per window. If hits are scarce, consult up to 64 visible groups and 128 entries for up to four IDs sharing participating buffers. Request those IDs again before culling, checking a 250 µs allowance between complete requests. Visibility, transforms and bindings must qualify anew.
5. Limit a capture to 4,096 draw ranges, 64 faces, 12,288 vertices and 49,152 indices. Skip targets larger than 4,096 pixels on either axis and skip busy submissions. Empty draws and zero coverage cannot establish agreement. Cached cascade reuse contributes no new sample.

This first subset excludes active drawables, flexible objects, attachments, rigged, masked, blended, separate glTF passes and sculpted non-mesh volumes. The test replays a subset in both targets. A match cannot certify missing casters or culling, the final lighting pass, or the rest of the map.

## Comparison contract

The reference follows the unrigged solid pass in `Firestorm_Release_7.2.5.81788`, class 1 deferred `shadowV.glsl`. It applies a combined matrix to a baked position with W set to one. The two targets share the current cascade projection and receiver-independent raster state. This is a geometry comparison within the current viewer. The captured camera and shadow policies can differ from the oracle.

The [new Slang vertex stage](shaders/sun_depth.slang) reproduces the face writer's pairwise affine additions before the combined shadow transform. M5Sun required an invariant output on the candidate alone. [M5SunParity](49-sun-parity.md) corrects that asymmetry. [Generation checks](proof/sun_depth.py) guard the precise expressions, output qualification, 128-byte placement stride and base instance. The [GL 4.6 pass](gl46/sun_check.h) renders a single indexed indirect batch from the position arena. The reference submits one direct indexed draw per face.

Compare two native-size D24 images at identical integer coordinates. The reference query counts passing samples including overdraw. The difference query counts pixels with unequal stored depth, including coverage changes, without averaging or tolerance. A fence gates result collection and reuse. A pending sample can defer the next one. Shutdown drains the final sample.

## Offline checks

* [The driver test](proof/sun_depth_test.cpp) detected a one-code D24 error. The full batch covered 4,096 samples with zero differences and reused all 64 meshes on repeat. Both coherent and explicitly flushed mappings passed, including resize, depth clamp, culling, excessive input and GL state restoration.
* The isolated viewer forced an empty first selection, then used the next pre-cull request to recover all six faces in one merged draw. Trimming its index range selected five. A stale display could not publish. A separate box at 3,576 m produced 20,480 passing samples, 36 indices and zero differing pixels.
* Cold and warm stochastic starts, Legacy bypass, context admission, mixed-size presentation and shutdown passed on the RTX 5070 Ti. The pre-swap copy matched all 3,504,640 pixels. Against the older M5Media captures, only the embedded web panel changed. In a [fresh M5Media comparison](evidence/m5-sun-login.json), the first 1280 × 800 frame matched completely. The control panel became black or nearly black at 1024 × 768 and on return to 1280 × 800. The candidate panel retained content. Every pixel outside the panel matched in all three pairs. Web content parity after resize remains unproven.
* [The record checker](proof/live_records.py) rejects incomplete and inconsistent classifications. [Pose reads](../../indra/newview/render_extract/record_pose.h) report the cached palette, direct joint data or one of twelve failure reasons. Reuse lasts only for a single ownership walk. Actor-owned outfits still need independent certification of the base body.
* [Lamp and texture checks](adapters/input_diagnostics.h) separate rejected point and projector inputs by reason. Missing texture commands count once in priority order, required, uncertain, then unused. Individual slots distinguish absent textures and unpublished GL names. An unpublished name alone cannot establish that a texture is still loading. No new fallback changes shading.
* The release Legacy source check flags the pre-existing `render_extract::cascade` observation. All marked regions match M5Media at `022d9ed68ae`. With only that observation excluded in memory, the checker accepts the protected reference excerpts. The reference set was verified against Firestorm 7.2.5. The checker and its reference files are unchanged.

The [C++20 inventory](evidence/cxx20-files.csv) records lexical indicators. Also review [record_frame.h](../../indra/newview/render_extract/record_frame.h) where `a.key != b.key` uses rewritten equality from [record_journal.h](core/record_journal.h). The `contains` call in [llviewerregion.cpp](../../indra/newview/llviewerregion.cpp) uses an unordered map. No whole-file CI exemptions follow from either finding.

## Signed-in acceptance

Use the usual stochastic configuration, sunlit solid scenery and a populated area with attachments, local lights and transparency. A normal teleport followed by at least a minute at the destination also exercises delayed cleanup. Quit normally for the final counts. No specific route or manual recording is required.

For analysis, run `python -B experiments/llrender/proof/live_records.py --sun --world <log>` on one completed session. Require all four covered cascade bits, zero changed pixels, zero invalid samples and zero capture failures. Reconcile avatar outcomes, lamp frames and texture slots independently. Preserve skipped, busy, late and over-budget counts when reporting coverage. A successful accounting result can still identify inputs that need repair. Analyse [region teardown](48-teleport-lifecycle.md) separately from the geometry gate.
