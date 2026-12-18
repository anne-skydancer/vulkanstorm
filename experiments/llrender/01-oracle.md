<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 1 · What the new renderer must preserve

[Design index](README.md) · [Next, architecture](02-architecture.md)

## Evidence boundary

| Role | Identity |
|---|---|
| Behaviour shared with the reference viewer | [Firestorm_Release_7.2.5.81788](https://github.com/FirestormViewer/phoenix-firestorm/tree/4ac201fdc56127de27de34567286885f4e75d194) · `4ac201fdc56127de27de34567286885f4e75d194` |
| Reference library tree | `0a0a8b9e26c22a42b6f18084f2c47b027a1a3144` |
| Reference shader tree | `8c62b8b658d2d2ed5ba7ec03dc0bae6899f329e9` |
| Observed build | Local Firestorm-OpenJPEG 7.2.5.81788 log, 22 November 2026, RTX 5070 Ti, GL 4.6.0 NVIDIA 621.14 |
| Future integration surface | `origin/vkstorm-devel` at `0fae08008da80a4f08343c72926aa8c87b3907c8`, confirmed against the remote for this study |

The reference tag resolves identically in both local repositories. The historical log supplies version and startup evidence. Its build label alone cannot attest binary provenance. The proof used a different driver, 621.47. Never compare the two as a timed pair.

**Windows distribution pin.** The AVX2 release installer and extracted viewer both returned Valid under Windows Authenticode with signer The Phoenix Firestorm Project Inc and certificate thumbprint `E5868B6707F7FC29AE01A5453C7C5E5F40CC59F3`. The [identity record](evidence/firestorm-windows.json) contains both SHA-256 digests. The release manifest and executable version agree on 7.2.5.81788. All 224 packaged shader paths and contents match the tagged Git blobs byte for byte. Initial qualification was static. [M0](08-observations.md) subsequently ran the pinned executable from a private extraction on driver 621.47. The pin identifies the distribution. It cannot establish the provenance of the historical log.

From the repository root, `python -B experiments/llrender/proof/distribution.py "path/to/Phoenix-Firestorm-Releasex64_AVX2-7-2-5-81788_Setup.exe"` rechecks the recorded hashes, build metadata and shader identities with 7-Zip and the local reference tag. Supply `--seven-zip` with its executable path if needed. The checker hashes archive output in memory and stores no extracted source or binaries. Signing status was observed separately at initial qualification. The strict capture comparator now accepts only the recorded Windows reference binary digest. Another reference platform needs its own verified pin.

**Clean-room method.** This is an independently written design and fixture. Inputs were project goals, tree and distribution identities, filename-only symbol-presence scans, selected method names, sanitized runtime labels, API specifications and analytic geometry. No renderer bodies, shader formulas, CPU twins, test outputs or shadow implementation from either viewer were used as implementation templates. The scanner searches source text mechanically and emits paths and indicator groups. The scope pass saw identifier names. This is a single-author, interface-informed process. It does not certify organizational separation of two engineering teams.

The later [floor investigation](08-observations.md) inspected the existing vertex shaders and corrected the M1 integration viewer. The [optional comparison](07-proof.md) compiles the original Firestorm and modified M1 stages separately as test subjects. Only the independent Slang programs implement the redesign's geometry control. The original viewer's coverage loss on physically separated surfaces is a documented exception to image parity.

The [cutout test](07-proof.md#cutout-shadow-pass) loads two pinned Firestorm fragment files as subjects. Their declarations define the adapter interface. Observed depth writes across texture and vertex alpha sweeps distinguish the PBR, classic and fullbright policies. Only the adapter reads reference shader files. The Slang pass has no dependency on either viewer.

For implementation, keep an observation record for each behavior. It may contain inputs, state transitions visible to a caller, output images and measurements, error behavior, identifiers needed for integration and a specific test. Do not pass reference source fragments, translated shader bodies, generated legacy binaries or copied algorithms into the new modules. Record provenance for new mathematical or third-party components. Keep original copyright headers on any retained integration code and GPL-3.0-or-later identifiers on the new work.

## How wide the replacement is

[The inventory](evidence/oracle.csv) has one row per path, its Git blob identity, selection reason, matched vocabulary and first review owner. The [scanner](proof/inventory.py) pins both revisions. The routing column is a triage assignment. A path can contribute to more than one test.

| Non-overlapping set | Paths | Why it matters |
|---|---:|---|
| Entire `indra/llrender` tree | 53 | Includes headers, an inline file, build definition, fonts, utility drawing, images and target management. |
| Entire `indra/newview/app_settings/shaders` tree | 224 | 193 class 1, 10 class 2, 19 class 3 and two error shaders. Includes utilities as well as stage sources. |
| Other translation units with API indicators | 314 | 253 in newview, 44 in llui, seven in llwindow, six in llappearance and one each in integration tests, inventory, physics extensions and primitive. |
| Additional producer boundaries | 4 | Mesh repository, texture fetch, texture cache, texture animation. These still affect the picture. |

The third group includes **47** files with raw GL or context indicators. Comments, tests and dead branches can match. Headers outside llrender, generated sources, callbacks, dynamically loaded entry points and indirect dependencies can escape it. No count is a count of live calls. Before removing a bridge, supplement the list with compilation database references, linked-symbol checks, event traces and a zero-unowned-caller review for every supported platform. A source scan alone cannot close a behavior.

The [migration delta](evidence/migration-delta.csv) identifies 143 differing rows and 58 rows unique to the target scan. Treat the latter as a separate review queue. Examples are stochastic alpha, atmospheric tables and clouds, skin palette buffers, clustered lighting and local shadow paths. Keep target-only behavior isolated while qualifying the Firestorm path. Record each deliberate extension, owner decision and enabled-mode delta separately. A difference in this list has no authority to define the reference image.

## Runtime evidence that changes the design

The observed run initialized GL and vertex pooling, started an image worker, loaded a shader cache and recorded basic, water, effects and interface shader milestones. Shutdown included font cleanup, pipeline and wearable cleanup, texture teardown and vertex buffer cleanup. The replacement therefore needs lifetime rules for consumers outside the world pass, shader cache invalidation and cancellation of asynchronous image work. The observed message sequence does not specify a required implementation order.

[209 cache hits](evidence/programs.csv) contain **206 distinct labels** after trimming outer whitespace. Repeated labels include normal debugging and reflection mip programs. A label cannot identify a program binary. The observed families include 16 numbered deferred multi-light entries, 32 numbered static and skinned material entries, 16 shadow-related loads, separate HUD PBR, skinned glTF alpha blend and mask shadow variants, terrain paint and height variants, sun probe, hero radiance, RLVa effects, gamma variants and three SMAA steps at four levels. Preserve their behavior when applicable. Neither 209 nor 224 is a required number of new programs. Cache order does not establish pass order.

## Ownership ledger

The names below are integration landmarks from the reference. The right-hand columns define replacement contracts. They deliberately split mixed responsibilities.

| Existing surface | New owner and data crossing the boundary | Required observation |
|---|---|---|
| llwindow, viewer window, app startup, feature manager, GL initialization, `llgl*` state and common functions | Surface negotiates a context. Device reports capabilities, epoch and failure. | Resize, minimized window, display scaling, context recreation and clean exit with outstanding work. |
| `llrender`, state scopes, immediate utilities, render sphere and nav primitives | Encoder accepts immutable draw descriptors. Tools emits lines, triangles and scoped overlays. | Matrix nesting, scissor restoration, adjacent batches, highlight, pathfinding and debug visibility. |
| Vertex buffer, drawable, face, spatial partition, scene manager, mesh repository and object list | Geometry owns ranges and immutable instances. Frame decides visibility and work. | Region crossings, sculpt and mesh LOD, negative transforms, partial arrival, object deletion, occlusion and rebasing. |
| GL texture, image, texture bridge, texture lists, fetch, media and dynamic images | Image owns versioned views, sampler identities, residency and transfers. Producers own bytes until accepted. | Mip replacement, discard levels, animated UVs, local edits, transparent borders, media stride, bake and readback. |
| Shader manager, GLSL shader objects and viewer shader manager | Shader builds a manifest and immutable programs. Pipeline keys select linked variants. | Cold and warm load, driver update, failed variant, mask, rigging, indexed inputs and specialization. |
| Render target, cube, cube array, postprocess | Targets owns attachment recipes and subresources. Post owns image transforms. | Exact extents, depth sharing, resolve, face orientation, resize and screenshot color. |
| Font registry, FreeType, SVG, bitmap cache, font GL and vertex buffers, UI image and 2D utilities | Overlay retains layout and fallback metrics in the viewer. A glyph atlas and command stream supply the device. | Kerning, emoji, scale, baseline, clipping, wrap, focus, caret and eviction with an in-flight frame. |
| `llviewerdisplay`, `pipeline`, draw pools, render masks and view callbacks | Frame builds view jobs. SurfaceMaterial, Avatar, Land, Sky, Alpha and Water classify work. | Compare categories, order-dependent results, hide flags, render masks, frame hooks and auxiliary effects. |
| Viewer joints, animation, attachments, rigging, local texture and wearable layers | Avatar produces pose, layer, bake and impostor versions. | Body, own attachments, alpha hair, layered clothing, animation, muted or hidden avatars and preview. |
| Nearby light selection, directional, spot and deferred lighting | Match the eligible lights and shadow assignments of Firestorm 7.2.5. Shadows returns per-light visibility. | Radius, falloff, color, projector texture, near clip, moving caster, shadow recipients, sun and moon changes. |
| Ordinary and hero probes, sky, environment, atmospheric, terrain and water components | Probe runs isolated captures. Sky, Land and Water use the same time and environment stamp. | Mirror handedness, irradiance, sky-only, under water, water exclusion, terrain seams and probe recursion. |
| Snapshots, 360 captures, thumbnails, minimap, glTF and model previews, selection, tools, HUD, UI and RLVa | Aux and Overlay request named views and taps. Policy filters visibility before any output. | Pick order, coordinate space, privacy restrictions, world-only versus composited capture, cancellation and row order. |
| Stubs and integration tests | Fixture builds data-only adapters. | No viewer singleton or real context needed for policy, ordering or allocation tests. |

## What Firestorm can establish for lights

The pinned viewer supports coloured lights and projector images. The [projector shader](https://github.com/FirestormViewer/phoenix-firestorm/blob/4ac201fdc56127de27de34567286885f4e75d194/indra/newview/app_settings/shaders/class3/deferred/spotLightF.glsl#L114-L121) uses scalar visibility for a selected projector. [Alpha cutoffs and stippled coverage](https://github.com/FirestormViewer/phoenix-firestorm/blob/4ac201fdc56127de27de34567286885f4e75d194/indra/newview/app_settings/shaders/class1/deferred/pbrShadowAlphaBlendF.glsl#L38-L55) also belong to the baseline. The [single](https://github.com/FirestormViewer/phoenix-firestorm/blob/4ac201fdc56127de27de34567286885f4e75d194/indra/newview/app_settings/shaders/class3/deferred/pointLightF.glsl#L93-L115) and [batched](https://github.com/FirestormViewer/phoenix-firestorm/blob/4ac201fdc56127de27de34567286885f4e75d194/indra/newview/app_settings/shaders/class3/deferred/multiPointLightF.glsl#L147-L168) point paths illuminate surfaces without tracing point shadows.

The [deferred comparison](proof/deferred_test.py) now exercises single and batched points, the volume and fullscreen projector fragments, scalar visibility and additive accumulation. The [subject adapter](proof/light_subjects.py) reads pinned Git objects into disposable scratch storage and records source and assembly hashes. Use [the lighting results](evidence/deferred.json) for the response to supplied G-buffer values and lights. Selection, shadow-map generation and matched viewer frames still have separate acceptance criteria.

| Effective mode | Expected result | Required comparison |
|---|---|---|
| Both extensions off | Reference light selection, attenuation, projector image, scalar shadows, alpha coverage and material response | Pinned Firestorm captures with matched settings and inputs |
| Coloured lamp shadows only | Intervening materials attenuate the eligible projector's direct RGB per ray | Analytic layer depths and transmissions, solid controls, areas outside the cone and other lights unchanged |
| Point shadows only | An eligible omnidirectional light loses direct illumination behind opaque or masked geometry | Analytic rays, then fully rendered six-face depth versus virtual pages at equal resolution |
| Both extensions on | Each eligible lamp contributes only the light reaching the receiver through its own blockers | Independently verified per-light results, their linear sum, page boundaries and stale-data rejection |

Firestorm's [nearby-light selection](https://github.com/FirestormViewer/phoenix-firestorm/blob/4ac201fdc56127de27de34567286885f4e75d194/indra/newview/pipeline.cpp#L6169), per-pass draw lists and [two shadowed spotlight slots](https://github.com/FirestormViewer/phoenix-firestorm/blob/4ac201fdc56127de27de34567286885f4e75d194/indra/newview/pipeline.h#L808-L810) define the reference for their respective passes. Include slot changes and fade history. M1 packets describe Vulkanstorm's own light selection, clustering and atlas placement. Use them for workload studies and extension tests only. A matching pair of light shaders with a supplied list still needs a separate selection and ordering check.

Use orthogonal switches. Selecting a colour model alone must never silently enable point shadows. A successful enabled-mode test supplies no Firestorm parity evidence. The [strict comparator](proof/parity.py) requires explicit disabled modes on a candidate even if every image byte happens to match. The [extension tests](05-point-shadows.md) use mathematical expectations and independent raster controls. A Vulkanstorm hotfix or a recording can identify a failure case without defining its correct result.

## Reference acquisition and difference policy

For every scenario in [the acceptance matrix](06-migration.md), freeze a run descriptor before capturing. Record the source tag, executable digest and build features, assets or authorized scene manifest, environment and clock, camera and clip matrices, region origin, animation tick, sample and seed, viewport, DPI, renderer and quality settings, driver, GPU, texture readiness, exposure history, view masks, UI state and capture stage. Align the public behavior that a setting selects, even if the implementations name it differently. Reject unpaired views. Never include credentials, chat, resident identifiers or private world assets in shared evidence.

1. Repeat the reference run first. Measure repeatability, including warm-up and streaming. Derive per-scenario tolerances only from that noise and accepted numerical changes. Store them before looking at candidate output. Keep coverage, IDs, draw order where significant, privacy masks and stale-resource checks exact.
2. Compare the signed and hashed reference provenance record with the requested tag when one is available. If a rebuilt reference is needed, inventory its feature and codec differences. A changed input is a blocked comparison. A current Vulkanstorm screenshot can diagnose a regression but cannot become the expected image.
3. For deterministic SDR captures, the included [comparator](proof/parity.py) checks strict identity, metadata and byte hashes. For scene-linear buffers add finite-value checks, absolute and relative error distributions, silhouette and per-material masks, worst tiles and spatial diffs. For time series align camera paths and inspect temporal variance, disocclusion, frame-to-frame flicker and transitions. Static averages can hide a one-frame stale shadow.
4. Classify each failure as mismatched inputs, introduced regression, pre-existing divergence, a shared defect, or an intentional extension. Reproduce and repair drift first. For a shared bug, preserve the failing observation and add an independent invariant, an explicitly named expected image delta and an unaffected-region check. Require disabled-mode controls for coloured lamp shadows and point-light VSM separately. A blank comparison or missing reference stays open.
5. Freeze approved outputs with digests, test IDs, driver and build provenance. Keep the underlying reference history, including rejected differences. No automatic rebaselining from a candidate.
