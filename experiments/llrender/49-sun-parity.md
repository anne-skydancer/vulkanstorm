<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 49 · Solid sun geometry and shared glTF bindings

[Design index](README.md) · [Capture contract](47-solid-sun.md) · [World counters](evidence/m5-sun-world.json) · [Mesh replay](evidence/sun-replay.json) · [Viewer checks](evidence/m5-sun-parity-viewer.json)

**The original M5Sun run failed. The [M5SunParity rerun](evidence/m5-sun-parity-world.json) passed.** On 20 December, 14:11:49–14:29:09 UTC, 594 of 763 comparisons had reference coverage across all four cascades. There were zero changed depth pixels, zero differences in 5,936,176 CPU vertex checks and zero record faults across 1,305 sweeps. All 23,692,584 rigged pose visits succeeded and no lamp input was rejected. The 13,025 alpha commands missing a required GL name remain a separate qualification issue. This admits only the eligible solid subset described below.

## Session result

On 20 December 2026 the observer opened at 12:52:55 UTC and the viewer exited normally at 13:49:54. The device accepted 155,310 world packets. The recorder saw 155,325 pre-cull visits, including 15 without world packets at shutdown. It compared 31,166 face submissions in two private D24 targets. A single unequal stored depth fails the comparison.

| Cascade | Compared | Covered | Covered with unequal depth | Unequal pixels |
| --- | ---: | ---: | ---: | ---: |
| 0 | 583 | 434 | 410 | 90,733,419 |
| 1 | 639 | 629 | 605 | 10,241,482 |
| 2 | 174 | 169 | 131 | 110,901 |
| 3 | 146 | 137 | 93 | 63,434 |
| All | 1,542 | 1,369 | 1,239 | 101,149,236 |

The 173 comparisons without reference coverage had no differences. Reference samples count overdraw and cannot serve as a denominator for unique pixels. There were 9,014 empty attempts, 189 busy submissions and six late captures. The sampler also counted 316 skips and 33,121 budget exclusions. It found no invalid samples or capture failures. Differences occurred on 43 of 48 covered batches with all meshes resident, 442 of 525 with all meshes freshly uploaded and 26 of 42 single-face batches. Neither reuse nor merging is necessary to reproduce the failure.

### Clouds and projection

Clouds can darken direct sunlight and change visible shadow contrast. The [cloud map update](../../indra/newview/pipeline.cpp#L10632) and [cloud transmittance lookup](../../indra/newview/app_settings/shaders/class1/windlight/atmosphericsFuncs.glsl#L73) remain active under the usual conditions. The [capture](../../indra/newview/render_extract/sun_capture.h#L169) forms one clip matrix per region from the current cascade. Both draws receive those same values. The [private comparison](gl46/sun_check.h) runs at presentation using depth only, with no cloud, intensity or screen colour input. A changing sun direction can change the projection between captures. It cannot give the two draws different matrices within a capture.

### Precision failure and replay

M5Sun injected `invariant gl_Position` into only the Slang output. The reference follows Firestorm 7.2.5's unqualified directional solid transform. The original axis-aligned checks missed the discrepancy. M5SunParity removes only that injected line. Both precise expressions remain, with seven arithmetic operations checked for `NoContraction` in [the generator](proof/sun_depth.py). The visible shader trees and the Slang source are unchanged. The [driver regression](proof/sun_depth_test.cpp) adds an oblique light at 3,576 m and retains a deliberate one-code depth failure.

The [replay](proof/sun_replay.py) checks that the original generated header from `3d6a89975bd` and the current header differ by exactly that line. It drives the [same GL pass](proof/sun_replay.cpp) with all 2,000 decoded faces, 4,822,194 indices per view and four synthetic placements and light angles. Twenty-two oversized faces are split at triangle boundaries only in this offline test. All faces, including weighted sources, are treated as rigid. Both variants use the same positions, independent pairwise CPU bake, matrices, 512 × 512 D24 targets and index order. On the RTX 5070 Ti with NVIDIA 621.47, both produced 62,494,412 reference samples. The original disagreed in all 688 batches with 27,409,537 unequal pixels. The corrected output matched every pixel. The test uses private source data and synthetic transforms. The signed-in log retained counts only, so it cannot be replayed as a scene.

A separate CPU check compares each selected local position after the viewer's own affine transform against the baked XYZ stream. It keeps both streams intact. A deliberate single-vertex change must register exactly once. This separates stale input from shader arithmetic if a live difference remains.

## Shared material records

All 28 faults across 1,691 sweeps were in `look.base.resolved`. The journal counted 18,990,312 matching visits and examined 49,442,115 face entries. The log does not identify the individual texture or its old and new values.

[Texture resolution](../../indra/newview/llviewerobject.cpp#L5684) can update a shared glTF base through one face while another object retains a record of the previous binding. The [observer](../../indra/newview/render_extract/record_session.h) now tracks base asset subscribers by lifetime and verifies actual base identity before marking another object's appearance dirty. A private override can still depend on the shared base. Death detaches the subscription, including deferred admissions. Unchanged texture assignments leave the listener idle.

The [signed-out test](../../indra/newview/render_extract/record_fixture.h#L110) reproduces the stale field with two volumes, duplicate slots and one private override. The change prompted exactly two appearance reads and no placement, mesh or skin reads. Thirty-two repeats added no reads or writes. Both subscribers retired. This establishes a mechanism for the observed field and leaves live confirmation outstanding.

## Other recorded inputs

* Of 43,971,571 rigged visits, 43,970,136 reconstructed a pose from joints. The other 1,435 comprised 658 uninitialized joint bindings and 777 failed transform checks. Keep the existing drawing path for unverified poses. These counts do not measure disappearing avatars.
* The light observer accepted 16,685,499 visits. All 66,975 rejected visits were projectors, with 58,967 angle and 8,008 length checks. No point-light input failed. These counts alone do not measure visible lamp defects.
* Of 55,239,115 alpha commands, 134,573 lacked at least one required GL texture name. All 175,406 affected required slots had texture objects with no published GL name. The observer cannot identify the cause or the final sampled colour.

## Frame stalls

Twelve world frames took at least one second. Seven were dominated by [the call to generateSunShadow](../../indra/newview/llviewerdisplay.cpp#L999), two by network handlers, two by priority builds and one by UI. None recorded a private depth comparison for that display. Earlier GPU submissions may still have been pending.

* At 13:17:46 UTC, frame 100974 took 6,512.883 ms with 6,444.592 ms in the shadow scope and 78.125 ms of main-thread CPU time for the whole frame. The timing indicates a long period off CPU. The scope includes multiple kinds of shadows. It does not identify the blocking operation. System commit headroom was about 1.57 GiB at the preceding sample, down to 0.37 GiB earlier in the burst. The measurements do not establish memory pressure as the cause.
* The [six complete DisableSimulator observations](48-teleport-lifecycle.md#m5sun-dispatch-timing) all spent the most time compacting the global dead list, including final releases. At 13:17:48 and 13:33:46, the two slowest handlers took 1,278.656 and 1,338.176 ms. Compaction took 1,087.959 and 1,155.410 ms respectively, with 17,895 and 10,001 dead entries. Cache work took 15.792 and 42.737 ms. Intervals are nested. The shadow stall and these removals are separate frames.

## Signed-out viewer checks

The [Tracy build](evidence/m5-sun-parity-viewer.json) passed cold and warm stochastic startup, Legacy bypass, worker admission, resize and shutdown. The pre-swap copy matched all 3,504,640 pixels. At the initial three-second resize interval, the embedded page differed from the earlier M5Sun captures. The surrounding UI matched. A [fresh paired run](evidence/m5-sun-parity-login.json) with six seconds per resize matched every pixel, including the page, at 1280 × 800, 1024 × 768 and again at 1280 × 800. These are login checks only.

The [C++20 inventory](evidence/cxx20-files.csv) still flags 123 files. In the edited set, `gl46/sun_check.h` uses `std::span`, `std::as_bytes` and `std::bit_cast`. The latter moved one line. The key comparison in `sun_capture.h` also depends on C++20 equality in `mesh_store.h`. Neither finding warrants skipping a whole file during modernization.

## Signed-in check procedure

Run **`build-vc180-m1/newview/M5SunParity/RelWithDebInfo/vulkanstorm-m5-lod.exe`** directly. Keep stochastic shadows on. Use sunlit solid scenery and a populated area with attachments, materials and local lights. Allow loading, move the camera naturally and quit normally. No recording, clear sky, teleport or repeated route is required.

Analyse one completed log with `python -B experiments/llrender/proof/live_records.py --parity --world <log>`. Require all four covered cascades, a positive vertex count, zero baked position differences, zero differing depth pixels, zero invalid samples, zero capture failures, clean record sweeps and reconciled diagnostics. Even a pass applies only to [the eligible rigid subset](47-solid-sun.md#which-vertices-enter-the-comparison). Preserve the current path for everything else.
