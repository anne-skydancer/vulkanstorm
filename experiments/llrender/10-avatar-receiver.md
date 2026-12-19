<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Whole-avatar shadow detail and fixed-layer cost

The two [previous walks](09-point-quality.md#two-longer-walks-on-the-direct-launch) show abrupt lighting changes. They lack the light identity and depth samples needed to diagnose an individual transition. A private redraw using the same atlas resolution and the same filter can establish current-pose agreement and still share the same visibility error. This experiment adds an independent geometric reference and a separate cost measurement on an ordinary launch.

## What changed for the avatar

The existing local shadow lookup measures depth bias in texels. At normal incidence 4 m from a point source, a 128-wide face ignores a solid blocker up to about 82 mm from its receiver. At 512 the threshold is about 16.6 mm. Both use a 16-texel guard per edge. The [controlled driver sweep](evidence/point-gap.json) shows that the coarse grid also moves an edge in much larger steps.

The [receiver policy](../../indra/newview/llshadowreceiver.h) starts with the same whole-body bounds and half-metre padding used for current-pose admission. A face qualifies when the box reaches the light sphere and the face interior. For a projector it must also reach the authored beam. This covers the back, limbs and all sides of a cube corner. Camera direction never enters that decision. An off-beam avatar can still cast on other surfaces.

The [viewer](../../indra/newview/llprojectorshadows.cpp) computes the ordinary atlas level first. At most one quarter of atlas area goes to extra receiver detail. The common minimum ranges from 128 to 512 including guards. A request costs the entire square even where the ordinary allocation is already larger. All faces keep at least their ordinary target. A one-second hold retains the resolution request after exit. Pose and lamp eligibility still update every display. Non-receiver resizes can take several displays to drain as before.

When a common 512 floor no longer fits, distribute remaining capacity in stable lamp order to all retained faces of each lamp together. The [pressure test](proof/receiver_test.cpp) adds a 65th face at a three-face corner on an 8192 atlas. Only that lamp drops to 256. The other 62 faces keep 512. The test removes the extra face, checks the hold, then checks recovery. The mixed-layout sweep covers 708 successful real buddy plans. If a repack fails, withdraw extra detail before reducing the ordinary level.

The [room demand replay](evidence/receiver-demand.json) finds 249 face requests across nine censuses, of which 149 are point faces, 80 wide projectors and 20 narrow projectors. The largest census needs 39 faces, or 15.23% of an 8192 atlas charged at full 512 squares. Combining each sample with the entire previous census peaks at 59 and 23.05%. Those snapshots are roughly ten seconds apart. The union tests capacity and cannot reconstruct intermediate frames. In another walk, 10,523 of 10,529 selected self-overlapping point faces were below 512. The earlier selection had a ten-lamp limit and sampled only one face per lamp.

## Independent visibility check

The [GL replay](proof/avatar_visibility.py) uses six recorded poses of the inferred camera-followed avatar, all 699,386 covered pixels across six enclosing views per pose, and 86 admitted point faces. It draws both windings of all nonzero base-alpha geometry at five controlled widths. The receiver comes from the winning primitive. The fragment program executes the existing viewer cube filter. An independent double-precision triangle traversal tests the ray from each lamp to the same receiver, excluding the 5 cm near clip and final 1 mm axially. Visibility below 0.5 counts as blocked. No knee patch or other selected body region stands in for the whole avatar.

| Set | Pairs | Disagreement at 128 | Disagreement at 512 |
|---|---:|---:|---:|
| All covered point-face comparisons | 5,752,333 | 40.815% | 12.837% |
| Rear view | 1,193,957 | 35.723% | 12.068% |
| Facing a lamp within reach | 2,373,303 | 16.585% | 8.855% |
| Rear facing a lamp within reach | 560,832 | 15.912% | 8.596% |

Across the [six poses](evidence/avatar-visibility.json), the lamp-facing set lost 191,779 false-light decisions and gained 8,313 false-dark decisions. The latter includes soft edges classified against a binary centre ray. All-view counts include back-facing surfaces that may contribute no direct light. The experiment excludes other casters, transparency, texture discard, shading normals, contact shadows, lighting weights and final colour. It cannot certify a video event or prove flicker is gone.

GPU median and p95 for the isolated pre-skinned avatar point draw changed from 0.419 and 0.520 ms to 0.387 and 0.507 ms. The fixed guard covers a narrower angle as resolution rises, reducing submitted triangle instances across the poses from 38,056,647 to 28,291,244. This is a layered indirect replay with cluster culling and layer clears. The live viewer has separate submissions, room geometry, skinning, shading, layout changes and presentation. Compare full viewer FPS separately.

## Why the frame budget is exceeded

The [ordered pass analysis](proof/fixed_budget.py) matches the [original six Tracy segments](evidence/quality-walks.json) and checks every CPU and GPU distribution. The recorded current-pose mode bypasses the old own-avatar pick exemption. Each ordinary pick charges at least 0.05 ms against 1 ms. An oversized progress item runs alone. At most eight additional new tiles can follow. Discarding the first 28 fixed calls in **every** accepted display therefore leaves a lower bound on mandatory fixed redraws. These are native point fills or repairs and the fixed layers required before current poses can be published.

| Walk | Matched displays | All fixed calls | Minimum mandatory GPU ms per display |
|---|---:|---:|---:|
| Club to terrace | 269 | 52,804 | 47.01 |
| Main floor | 202 | 45,540 | 54.15 |

The [lower bound](evidence/fixed-budget.json) is 85,156 of 98,344 calls and 91.92% of fixed GPU time. In 385 displays this suffix alone exceeded the entire 40 ms frame budget at 25 FPS. Tracy affects timing. These measurements cover local fixed casters and all their receivers. The traces cannot split time by visible ground pixel, by lamp type or by individual cause.

456 of 471 displays had fewer fixed passes than dynamic passes. If all drawn tiles were invalidated in the same display, every submitted dynamic face would first need a fixed draw. Under stable lamp reads, successful refreshes and complete markers, at most 15 displays could fit that explanation. Previously pending work and broad local invalidations remain possible. A transient failed fixed refresh could also break the inference in the recorded build. The new group check rejects a pending or resampled base after a failed refresh.

## Avoidable work and direct measurement

* The active root and its spatial bridge share a viewer object's transition bit. A bridge's own drawable state can report inactive while the actual root is active. The [activity check](../../indra/newview/llshadowbridge.h) resolves only a live, mutually linked owner in that bridge's partition. Ambiguous, detached or dead bridges retain the dirty extent. Real transitions, server flag changes and fixture edits still invalidate. The [alternating-event test](proof/bridge_test.cpp) takes 128 synthetic notifications down to one push for a steady active mover. It also checks all 128 ordinary flag combinations. The old traces contain no count of these false transitions.
* A successful fixed draw has already copied its depth to the live layer. Skip the second copy only within the same frame and before any avatar writes. A previous frame's depth cannot qualify via this shortcut.
* A positive local alpha cutoff makes the per-tile dither origin unused. Keep the sun updates and scope reset. The [four-fragment GL control](evidence/local-origin.json) compared 409,600 local depth samples bit for bit at different origins and viewport positions. The zero-cutoff controls still respond to the origin.

The [meter](../../indra/newview/llshadowcost.h) logs aggregate `ShadowWorkV1` rows every 64 active updates and on pool release. It collects no names, chat, identity, transforms or images. These rows go to the ordinary viewer log, which may contain unrelated private information. The [reader](proof/shadow_work.py) selects only the aggregate rows. Budget, first-fill burst, point repair, remaining fixed work before poses and the pose stage each get a GPU interval. The eight slots poll for completed timestamps. Delayed or invalid samples count as missing and never as zero. GPU intervals include intervening submission gaps. CPU totals cover successful passes and may overlap GPU work.

The first dirty hook travels with the box through deduplication, intersection and a queued change. It identifies the first request retained per tile, even when a later lamp repair also occurs. The meter separates repeated fixed draws in successive viewer frames, point versus wide versus narrow lights, effective receiver promotions, failed fixed draws, undersized active targets, stale poses and fallback faces. A single hook can reach hundreds of faces. Establish the distribution in-world before changing the invalidation rule further.

## Build isolation and validation

The rejected incremental executable with SHA-256 `5a6ac4dfc6163290849dacb7546870c9d364591e1fdd292c9b5a7b659c6822e0` failed before login on 18 December at 23:49 UTC. The shader manager checks `gPipeline.mInitialized` before loading programs. The linked PDB contained three different offsets for that flag, 0x12d6c, 0x12d74 and 0x1302c. The three shadow pool definitions had sizes 648, 656 and 1352 bytes. The old shader manager object predated both layout changes. Changing the link output name alone left incompatible translation units together. The startup assertion was a bind of an uninitialized program. The test process was closed without logging in.

The [receiver target](proof/receiver.targets) now gives the viewer its own object directory, precompiled header, compiler database, executable and linker symbols. [Startup verification](proof/receiver_check.py) checks for a unique pipeline and pool size and unique initialization offsets before a test launch. A layout change still needs a fresh matching object set. The scratch launcher watches for startup errors and owns cleanup of the prelogin child. The direct startup has the recording environment cleared. Two additional starts check cold and warm cache operation with the recorder. These runs cannot establish in-world performance.

The [19 December startup receipt](evidence/receiver-startup.json) covers all 840 new viewer objects, one 78,848-byte pipeline layout and one 1,352-byte pool layout. A fresh linker PDB was necessary to remove old type records even after recompiling the objects. The direct and recorded launches all logged current poses and whole-avatar detail, handled the resizes and closed cleanly. The Windows command-line parser ignored the requested loopback login URI. All checks used blank profiles, automatic login disabled and no login input. The launcher now omits that ineffective argument on Vulkanstorm. These profiles do not isolate network access.

For development, build from the repository root with the existing configured tree. Keep the staging directory and prior binary pins. The prelogin command only exercises the isolated login screen. The final check reads the saved receipt without launching.

```powershell
$p = 'experiments/llrender/proof'
$obs = 'reports/llrender/observations'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
$props = (Resolve-Path "$p/receiver.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$p/receiver_check.py" --prelogin
python -B "$p/receiver_check.py"
```

The following checks use existing private evidence, the NVIDIA driver and the same toolchain. The six Tracy exports need the corresponding per-trace `-zones` directories from the direct capture.

```powershell
& "$p/schedule_test.cmd"
python -B "$p/quality_policy_test.py"
foreach ($test in 'bridge_test','point_grid_test','receiver_test') {
    g++ -std=c++20 -Wall -Wextra -Werror -O2 "$p/$test.cpp" -o "$env:TEMP/$test.exe"
    if ($LASTEXITCODE) { throw $test }
    & "$env:TEMP/$test.exe"
    if ($LASTEXITCODE) { throw $test }
}
python -B "$p/shadow_work.py" --test
python -B "$p/local_origin.py" --verify
python -B "$p/avatar_visibility.py" "$obs/20261218-183044-room" --verify
python -B "$p/receiver_demand.py" "$obs/20261218-183044-room" "$obs/20261218-180721-room"
python -B "$p/fixed_budget.py" "$obs/20261218-231755-direct"
```

For attended qualification open `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-receiver.exe` directly. Allow the avatar and room to finish loading, then walk normally with the back visible under the problem lights and across the main floor. No precise route, timing sheet or extra recording is required. After a normal exit, the local analysis reads `Vulkanstorm.log` before another start rotates it. Keep the raw log private. Compare active windows with the previous ordinary reports and the 25 FPS moving floor. Full-frame FPS and the phase timings answer different questions.
