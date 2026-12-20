<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 52 · Keeping a large worn mesh in the shadow

[Design index](README.md) · [Initial body visibility and sun handoff](50-sun-live.md) · [Six-pose comparison](evidence/waist-fit.json) · [Prior wearer regression](evidence/m5-fit-replay.json)

Run **`build-vc180-m1/newview/M5Fit/RelWithDebInfo/vulkanstorm-m5-lod.exe`** directly. This isolated RelWithDebInfo executable inherits the directional handoff from M5SunLive. The wearer change affects the reduced local-light caster. Beauty geometry, Legacy, sun avatar geometry, point-light resolution and the eight-sample, four-read filter retain their previous paths.

## The missing waist

An initial replay of the actual reduced stream exposed a hole between the upper and lower outfit. The next local capture included the source pose and confirmed missing geometry in all six fully loaded samples. The widest empty band ranged from 2.47 to 16.85 mm in a 20 cm slab centred 1.16 m above the lowest visible source vertex. The source had no empty band there. This is measurable before sampling the shadow map.

The topology-aware simplifier targeted one sixteenth of the input, but could only take one heavily divided face from 86,103 triangles down to 27,992. Its output was below the previous 50% rejection threshold. The other worn fits required 36,516 triangles. With 64,508 requested against a 49,152 limit, the live fitter dropped the complete waist face. The repeated 36,856-triangle stream included 340 system hair triangles outside that budget. The body visibility change had correctly blocked the hidden system torso.

## Selection rule

[The fitter](../../indra/newview/llproxyfit.h) now tries one additional spatial reduction for a topology result above a quarter of the attachment budget. The target is 12,288 triangles. Validate the output count, triangle alignment, source indices and actual vertex reduction before accepting it. If that retry fails, preserve the topology result and the existing total budget check. The retry runs at bind-space recipe construction. Motion still uses the current pose and there is no per-lamp simplification. A fixed target makes the cached selection independent of the order in which the other attachments arrive.

[The GPU proof](proof/waist_fit.py) compares the full pose with each alternative in eight synthetic horizontal lamp views per pose. Each candidate uses 12,582,912 receiver samples. Retention is the fraction of shadowed reference pixels still shadowed at a 50% threshold. The aggregate also counts extra pixels and continuous visibility error. Visible source geometry uses positive base alpha as an opaque, two-sided approximation.

| Spatial target | Worn triangles | Remaining budget | Whole silhouette retained | Waist retained |
| --- | ---: | ---: | ---: | ---: |
| Previous rule | 36,516 | 12,636 | 91.92% | 69.99% |
| 5,381 | 41,615 | 7,537 | 99.12% | 99.17% |
| 8,000 | 44,244 | 4,908 | 99.17% | 99.29% |
| **12,288** | **48,541** | **611** | **99.25%** | **99.36%** |

All three retries eliminated the measured gaps. The largest target retained the most reference coverage and reduced the average absolute waist visibility error from 0.02329 to 0.00065. It left only 611 triangles to spare on this outfit. The 8,000 alternative is worth revisiting during performance work. Further attachments, multiple oversized faces and unrelated outfits can still exhaust the cap. A spatial simplifier can join nearby vertices with different joint weights. These six samples do not cover every animation, and there is no frame-rate claim.

## Regression checks

[The C++ test](proof/proxy_fit_test.cpp) reproduces the source and warm-cache counts, exact retry threshold, rejected spatial results and a second pose without repeating the reduction. [The earlier six-pose wearer replay](proof/proxy_fitted_self.py) reproduced every selection and all front and back aggregate error measures from [the previous fit](evidence/proxy-fitted-self.json). This separately checks the original high-detail wearer. The full-input captures are private. Only aggregate measurements are committed.

## Integrated run

The [M5Fit viewer](evidence/m5-fit-viewer.json) passed cold and warm starts, Legacy bypass, resize, admission and clean shutdown. The executable SHA-256 is `8be4bdb4fc4a8cc00cd12b3a3d866025c4cd2c25e4589ca161c0ee919872fccd`.

The [timed home session](evidence/m5-fit-appearance-world.json) closed normally on 20 December 2026. After one loading block, all 105 complete blocks had 54 worn faces, two hidden and three unfitted. All 6,784 measured updates included the wearer. There were 21,817 lamp face submissions with the wearer and zero missed publications.

The [reduced stream and live counters](evidence/m5-fit-world.json) confirm 48,541 worn triangles plus 340 classic hair triangles. Applying `waist_fit.gap_mm` to the decoded pose gave a 0 mm gap. At 1.16 m, 292 triangles crossed the plane. Both wall projections were continuous through the waist. The three lower panels contained 22,598, 25,895 and 20,854 shadow pixels, all from worn geometry. System hair had no exclusive pixels at the 50% threshold in these projections. The bake contains some nonzero alpha. This does not establish visible hair at the sampled UVs or separate feet from shoes.

Across all four sun cascades the device transferred 15,628 complete draws and excluded exactly 15,628 originals. All 14,962,954 checked live positions matched. All 111 covered private comparisons matched depth. The 572 record sweeps reported no faults. Busy and incomplete submissions kept the previous path. The texture diagnostic still counted 84 missing required base names in 66,100 commands, so the transparency handoff remains gated. The run did not exercise a crowded venue or qualify stochastic image quality.
