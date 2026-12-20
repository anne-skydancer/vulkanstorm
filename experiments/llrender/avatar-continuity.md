<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Q04 · Keep visible avatars complete

[Mesh design](35-mesh-pipeline.md#avatars-and-rigged-meshes) · [Acceptance matrix](06-migration.md#acceptance-matrix) · [Frame budgets](34-frame-stalls.md#bounded-work-for-the-integration)

**A single unexplained disappearance or partial body blocks the renderer cutover.** Where a complete avatar is visible, the viewer must preserve it as the camera moves, the avatar animates and the crowd changes. The least detailed acceptable substitute is a complete, valid whole-avatar impostor. The main view never draws the simplified shadow caster.

## Candidate and evidence

Launch **`build-vc180-m1/newview/M5Lod/RelWithDebInfo/vulkanstorm-m5-lod.exe`** directly. The previous M5Stalls viewer is the half-diagonal control. The change to [rigged LOD selection](../../indra/newview/llvovolume.cpp#L1741) restores the full diagonal of the wearer's animated bounding box for regular rigged meshes. Control avatars, including animated objects on their own skeleton, retain the half-diagonal. Ordinary non-rigged objects keep their existing rule.

The [compiled comparison](proof/rigged_lod.py) extracts the calculation from Firestorm 7.2.5.81788, Vulkanstorm's earlier half-diagonal change and the working source. It checks shared expressions before compiling and supplies synthetic camera and bounding-box inputs. All [1,435,248 sweep cases](evidence/rigged-lod.json) match Firestorm. Control avatars have zero changes.

| Synthetic regular wearer, factor 3 and 60° field of view | Half diagonal | Full diagonal and Firestorm |
|---|---|---|
| First LOD 3 to 2 switch with a 2 m diagonal | 16.71 m | 33.41 m |
| 2 m diagonal at 25 m | LOD 2 | LOD 3 |
| Fixed camera at 25 m, diagonal 2.8 → 3.2 → 2.8 m | 2 → 3 → 2 | 3 → 3 → 3 |

The full diagonal moves the threshold. It cannot guarantee that a creator's lower detail is usable, prevent a different culling failure or repair a missing impostor. Retaining more detailed geometry for longer can increase draw cost and change the mesh used to fit a shadow caster. No changes were made to shader math, shadow resolution, smoothing, caster policy or Legacy shadow selection. Test motion and cost in world before acceptance.

### Material readiness during a detail change

The earlier M5Stalls viewer crashed at 00:56:08 UTC, after the clip. The exception thread unwound through `LLVOVolume::lodOrSculptChanged`, `setNumTEs`, `setRenderMaterialID`, `onMaterialComplete`, `markTextured` and the shadow dirty feed to the assertion in [getGLTFRenderMaterial](../../indra/llprimitive/lltextureentry.cpp#L596). The shadow feed skips attachments. This stack establishes a separate failure during geometry updates and provides no evidence that the dancer caused the crash.

Growing the [face list](../../indra/llprimitive/llprimtexturelist.cpp#L410) copies all the new entries together. The copies inherit the base and override but lack a resolved render material. [The viewer](../../indra/newview/llviewerobject.cpp#L5410) resolves one face at a time. Even a synchronous completion for the first new face can start a shadow scan while the next face is pending.

The [shadow scan](../../indra/newview/llshadowdirtyfeed.cpp#L155) now checks whether the material getter can be used. An unresolved override that prevents base fallback counts as potentially alpha for cache invalidation. The next notification after resolution still invalidates if the previous state was potentially alpha. Subsequent opaque changes can reuse the tile. The getter assertion, draw classification and shader inputs are unchanged.

Run `python -B experiments/llrender/proof/shadow_material_test.py` for the [compiled three-face regression](proof/shadow_material_test.py). It reproduces the previous assertion and checks the guarded scan, resolution, base fallback and legacy cases using extracted functions and test doubles. A separate local test linked the RelWithDebInfo primitive library and grew a real `LLPrimTextureList` from one to three entries with a metallic-factor override. Partial resolution, opaque completion, a masked material, clearing and base fallback all passed. Neither test runs a live scene.

## Why the camera and pose both matter

The earlier M5Stalls clip begins on 20 December at 00:43:11 UTC. Its camera moves around a dancer on a pedestal against a moving backdrop. The body vanishes while the nameplate and some small parts survive. The owner reported being below the non-impostor limit. [Six adjacent frames](evidence/avatar-framing.json) identify two losses and a return. The [measurement](proof/avatar_framing.py) uses the vertical gap between the overhead truss and pedestal as a framing reference.

| Time in clip | Frames, zero based | Observation | Projected gap |
|---|---|---|---|
| +12.300 → +12.333 s | 369 → 370 | Body disappears | 201 → 197 px |
| +16.967 → +17.000 s | 509 → 510 | Body returns | 238 → 238 px |
| +19.200 → +19.233 s | 576 → 577 | Body disappears again | 197 → 197 px |

Both losses end at the same measured scale. The last two pairs have unchanged landmark rows. These measurements do not identify a world distance, FOV, selected LOD or render path. The viewer log showed 20.0 and 20.4 FPS around the transitions. The cumulative one-second stall count stayed at nine between 00:43:18 and 00:43:33. There is no per-dancer LOD or impostor identity in those aggregate counters.

A common rigged distance and animated extent can switch several worn meshes together. A [NoGeometry face](../../indra/llmath/llvolume.cpp#L2358) can have index storage and zero coverage. The [ordinary avatar passes](../../indra/newview/lldrawpoolavatar.cpp#L848) can also be suppressed before [impostor rendering](../../indra/newview/llvoavatar.cpp#L6470) discovers an incomplete target. [Render-time policy](../../indra/newview/llvoavatar.cpp#L12349) is independent of the population threshold. These are separate failure paths. The recording alone cannot select one.

## Required publication rule

1. Decide eligibility per view after current policy, explicit exclusions, removals and conservative visibility. A valid occluder, clipping, an intentional invisible layer, detach or an explicit restriction must be respected. The reference must independently establish who is eligible. A missing candidate draw cannot excuse itself.
2. Freeze one choice per wearer, view and display **before** splitting the outfit into render passes. Use stable actor generation, appearance revision, attachment membership, skin and bake revisions, view and policy epoch. A per-display list index cannot identify an actor across frames.
3. Below the limit preserve the complete mesh path by default. Validate the actual resident LOD, active body coverage, palettes, bakes, masks and attachment resources together. Preserve intended alpha cuts and creator-authored missing faces. Reject a replacement that removes the visible body or an expected garment. Hold the last compatible complete geometry with the current pose until the replacement passes. A pending upload, late occlusion result, full batch or expired budget cannot authorize a hole.
4. When a separate valid policy calls for an impostor, prepare a replacement off to the side. Verify the complete outfit, usable coverage, view validity and all required channels before switching. Never clear the only usable target in place. Keep the existing compatible representation if preparation fails. Pin the active version through replacement and the final GPU reader. Never resurrect revoked content. Track first load separately from a regression after a complete appearance.
5. The visible choice is independent of the lamp caster. Keep the current pose coherent across geometry, depth, shading, picking and shadows. Charge impostor refresh to the budget. A failure to refresh cannot silently suppress an actor.

## How to qualify

* Sweep distance and FOV in both directions with frozen animation. Repeat with a fixed camera and a moving pose. Run below, at and above the non-impostor limit. Include a moving foreground occluder, animated screen, hair, alpha masks, worn mesh body, rigid accessories and a fully occluded interval. Test sorted and stochastic transparency.
* Force a pending lower LOD, a degenerate lower LOD, delayed skin or bake, exhausted upload credit, arena repack, invalid and partial impostors, a new appearance and an explicit detach. Confirm that every permitted transition publishes exactly one complete representation with no obsolete geometry.
* During qualification log anonymous actor generation, camera distance and FOV, animated extent, requested and loaded detail, visible parts and triangle counts, cull reasons, palette readiness, impostor decision and generation, and per-owner pixel coverage before and after depth and alpha. Check the entire actor on every display. Reject missing displays and stale or partial images. Keep performance measurements separate from diagnostic readbacks.
* [The paired coverage check](proof/avatar_continuity.py) compares independent M1WA masks for the **same owner, tick, view and permitted representation** in a deterministic replay. It checks both opaque and forward bits at every pixel. The reference must use a complete independent control, with the same intended occlusion and sampling. Compare a permitted impostor to its validated impostor control. Never compare unrelated live walks. Existing M1WA captures cover the local wearer. Remote-owner capture and in-world image acceptance remain open.

Run `python -B experiments/llrender/proof/rigged_lod.py` with g++ and the pinned Git objects. Run `python -B experiments/llrender/proof/avatar_continuity.py` for the synthetic positive and eight rejection controls, or pass two synchronized M1WA files. The [viewer checks](evidence/m5-lod-viewer.json) cover only the signed-out build and unchanged shader controls. The offline checks do not qualify the recorded scene.
