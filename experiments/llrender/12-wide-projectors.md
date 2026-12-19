<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Wide projectors under a fixed camera

**19 December 2026 · codex/llrender-redesign**

## What changed when the method changed

The owner switched Legacy → Stochastic → Legacy → Stochastic at approximately 19.667, 34.867 and 45.000 seconds in the 01:23:10 recording. The viewpoint stays fixed until 52.7 s. The viewer log identifies the precision build and shows the shadow pool being allocated on the two switches into Stochastic. The sorted alpha setting stays selected. The water pattern animates in both methods.

I measured a patch on the canopy above the right-hand doors at x 456–529, y 23–37 after area reduction to 640 × 360. Luma is 0.2126 R + 0.7152 G + 0.0722 B in display units. I excluded the first 20 recorded frames after each method change and the whole black frame at 48.467 s. Counts are consecutive changes larger than 20 levels. The original recording is 30 Hz and can repeat a viewer frame.

| Window in seconds | Method | Abrupt canopy drops | Largest absolute step | Median right floor |
| --- | --- | ---: | ---: | ---: |
| 0–19.667 | Legacy | 0 | 0.70 | 64.56 |
| 20.333–34.867 | Stochastic | 11 | 48.15 | 24.61 |
| 35.533–45 | Legacy | 0 | 0.69 | 64.09 |
| 45.667–48.467 | Stochastic | 6 | 48.76 | 24.19 |
| 48.5–52.7 | Stochastic | 5 | 49.10 | 24.59 |

At 27.733, 27.767 and 27.800 s the canopy measures 70.66, 22.51, 70.53. The left pool measures 76.28, 76.10, 76.21 and the right floor 24.59, 24.61, 24.61. This isolates a local transient. The persistent darkening of the right floor is a separate observation. Legacy ranks two projectors, while Stochastic shadow coverage includes more lamps and point lights. Different steady brightness alone cannot establish which illumination is correct. The old circular carpet patch is not evident in the oblique doorway pass around 60–62 seconds. This pass does not reproduce the original close-up.

## Failure in the scheduler

The projected image uses the live lamp transform. Each wide projector needs three or five shadow faces. The old scheduler could advance a single face when its turn came or when it was needed under moving geometry. The lighting pass selected the most recently drawn transform for the whole projector. Incompatible faces were omitted. The unchanged shader returns full visibility on a missing face. As the lamp rolls, the cube boundary can travel across a stationary wall. When a missing face is briefly refreshed a correctly blocked surface can suddenly darken. A texture animation without a change of lamp transform cannot by itself trigger this pose mismatch.

The [earlier layout audit](evidence/venue-layouts.json) found 52,200 missing wide-projector faces in 16,216 partially submitted lamp displays. An independent check of that older run found repeated single-display side returns with an unchanged camera, sometimes 0.48–0.58 s apart while several sides changed. These are separate sessions. The new recording has no per-pixel lamp or face identifier. The scheduler defect is reproducible. Its contribution to this particular canopy still needs confirmation.

## Change and scope

[Group completion](../../indra/newview/llprojectorgroup.h) runs in the [viewer](../../indra/newview/llprojectorshadows.cpp) after budgeted and required fixed passes, before dynamic composition. It visits only authored wide-projector face sets. A lamp with no ready faces remains under normal admission. Once any face is ready, missing or incompatible siblings with valid allocations are rendered at the current pose. A completely stale active lamp also updates under an exhausted budget. Already coherent faces receive no extra draw. A failed or unavailable face is counted, with a warning and retry on subsequent updates. The shader fallback for an actual resource failure remains unchanged.

The sample named `WidePoseSampleV1` describes one update at the end of each 64-update block. It records active and deferred lamps, partial sets before completion, attempted face draws, incomplete sets after completion and CPU time. The existing base phase includes that work. The sample can miss events between reports. No lamp identifiers or pixel captures are added.

The [C++ test](proof/projector_group_test.cpp) checks the three possible face sets, initial subsets, mixed light types, tolerance boundaries, rotation, failed repairs and retries. With only the front or the right side updated on each of 40 simulated rotations, 420 of 840 rays leaked through a solid blocker in each original control. Both corrected runs passed all rays, with 80 additional face draws per run. A separate [real filter test](proof/venue_seam.py) confirmed that a missing side returns visibility 1, and both sides of the blocked seam return 0 when complete. The [bare-floor proof](evidence/projector-orbit.json) repeated exactly, and point-grid and receiver tests passed.

The [startup record](evidence/projector-startup.json) verifies the previous binary, all 255 shader assets, layout and direct, cold and warm starts. The [target](proof/projector.targets) uses the matching precision viewer object directory and links a separate executable and PDB. The change is confined to the projector translation unit and a private helper. No avatar scheduling, shader file, bias, map size or quality budget changed.

The earlier viewer reported 40.2 FPS in the stationary Legacy window ending at 01:20:48 UTC and 12.5 in the Stochastic window ending at 01:21:09. The new build has no in-world timing yet. Completing active lamps can cost additional work. Correctness is the gate for this phase.

## Repeat the checks

```powershell
$p = 'experiments/llrender/proof'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
foreach ($test in 'projector_group_test','point_grid_test','receiver_test') {
    g++ -std=c++20 -Wall -Wextra -Werror -O2 "$p/$test.cpp" -o "$env:TEMP/$test.exe"
    if ($LASTEXITCODE) { throw $test }
    & "$env:TEMP/$test.exe"
    if ($LASTEXITCODE) { throw $test }
}
python -B "$p/venue_seam.py" reports/llrender/observations/20261218-190745-complete/packets/layouts.bin
python -B "$p/projector_orbit.py" --verify
python -B "$p/quality_policy_test.py"
$props = (Resolve-Path "$p/projector.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$p/projector_check.py" --prelogin
python -B "$p/projector_check.py"
```

For the in-world check, open `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-projector.exe` directly. After loading, use Stochastic and hold the view on the canopy for several cycles. The projected water should flow continuously and nearby solid shadows should remain. The viewer reports its samples automatically.
