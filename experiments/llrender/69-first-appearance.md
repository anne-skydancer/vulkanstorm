<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 69 · First appearance at the requested mesh detail

**Keep the loading cloud until the wearable meshes match the current view.** This applies to self and other residents on first appearance. Moving the camera or changing outfits after reveal does not re-arm it. The original unloaded-avatar override for other residents, HUD behaviour, texture readiness, body bakes, simulator attachment checks and ordinary post-load LOD policy remain in place.

## Why the low-detail body appeared

The old check accepted a loaded volume and available skin information. A volume can satisfy both while still using the repository's temporary coarse fallback. The requested LOD alone cannot establish what will be drawn. Waiting for the first visible draw would also be circular because the spatial bridge suppresses worn world geometry until the wearer is ready.

[LLVOAvatar](../../indra/newview/llvoavatar.cpp) now scans attached roots and their linked children, including meshes worn as bodies, feet, shoes, hair and clothing. It skips HUD points, detached or dead objects and explicitly hidden self attachments. [LLVOVolume](../../indra/newview/llvovolume.cpp) computes the initial demand from current world-camera distance. Ordinary rigged pieces use the wearer's full animated diagonal and the same camera selector as normal rendering. Rigid attachments use distance to the animated box and their own scaled radius. The control avatar of an animated attachment keeps its own LOD policy.

Skin metadata can precede the geometry manager's RIGGED flag. The first visible distance sort therefore retains the worn calculation across that gap. The request travels through the existing rebuild queue. A scan can promote at most eight pieces of one outfit, with 32 promotions shared across first loads per frame. The scan still checks every eligible piece. The desired LOD is resolved against authored levels. A finer already installed level is acceptable as the camera recedes. A lower fallback, unresolved skin or placeholder in place of a pending mesh keeps the cloud active.

The [gate](../../indra/newview/llfirstmesh.h) has a separate 60-second deadline from the first observed mesh wait. This is a recovery policy for a stalled request. A very slow healthy transfer can also reach the deadline and reveal incomplete geometry. A permanently unavailable asset or intentionally empty authored level cannot hold the outfit forever. The receipt counts these exceptions separately. The [presentation check](../../indra/newview/llavatarpresentation.h) also excludes a clouded wearer's body and attached animated objects from avatar shadow and impostor selection. Free-standing animated objects are unaffected.

## Validation

The [compiled test](proof/first_mesh_test.cpp) covers per-frame and per-wearer budgets, incomplete geometry, delayed skin, several pieces, approach and recession, resolved authored gaps, detach, failure and timeout. The [Firestorm LOD sweep](proof/rigged_lod.py) still reports zero mismatches across 1,435,248 cases.

| First appearances | Wearers | Worn meshes | Targets 0 / 1 / 2 / 3 | Checks held for coarse detail | Lower at reveal | Failures / timeouts |
| --- | ---: | ---: | --- | ---: | ---: | ---: |
| [London City](evidence/m5-opaque-city.json) | 29 | 3,127 | 222 / 32 / 2,521 / 352 | 479 | 0 | 0 / 0 |
| [Home](evidence/m5-opaque-world.json) | 1 | 26 | 0 / 0 / 0 / 26 | 14 | 0 | 0 / 0 |

In the city the local wearer alone spent 49 checks with a coarser mesh pending. All 26 pieces requested level 3 at reveal. Other wearers used all four levels. The counts measure checks and first-reveal events. They cannot establish elapsed wait from a frame count, identify every avatar in the region or detect an attachment that has yet to arrive from the simulator. The gate measures installed geometry and skin readiness. It does not wait on GPU feedback or texture mip level zero.
