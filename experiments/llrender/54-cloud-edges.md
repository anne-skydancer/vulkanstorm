<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 54. Cloud silhouettes in motion

[Chapter 51 diagnosis](51-stochastic-quality.md) · [Edge results](evidence/cloud-edge-fixed.json) · [Real sky results](evidence/cloud-edge-integrator.json)

The old checker could skip the cloud ray needed by a visible patch of sky and substitute clear sky. Its history then let the error survive after motion stopped. A depth-tested GPU reproduction now passes with zero erroneous sky pixels for constant overcast, including diagonal edges, odd image sizes and disocclusion. No transparent fragment shader participates in that test. This fixes a demonstrated source of bright fringes on opaque edges. The viewer's antialiasing and the separate transparency grain still need their own checks.

## Where the error entered

The live view renders one ray per group of four half-resolution pixels. The selected half pixel rotates over four frames. The old trace tested the depth footprint of that one half pixel. Reconstruction also used that trace for its three neighbours. A visible sky pixel could need any of those neighbours during final bilinear sampling. Skipped rays read as fully transparent clouds, indistinguishable from genuine clear sky. Reading that result into a spatial clamp or a reprojected history sample could sustain a bright patch even after a fresh ray became available.

The implementation changes just [the live trace](../../indra/newview/app_settings/shaders/class1/deferred/cloudsVolTraceF.glsl) and [the reconstruction](../../indra/newview/app_settings/shaders/class1/deferred/cloudsVolReconF.glsl). The [viewer](../../indra/newview/llvolumetricclouds.cpp) already allocates the two floating-point targets with rounded-up dimensions and supplies both sizes to these passes. Its existing history reset on discontinuity still applies.

- A half pixel at index `h` receives nonzero weight from the full pixel `x` when `abs((x + 0.5) * halfWidth / width - 0.5 - h) < 1` before clamping. For even widths that interval covers `2h−1 … 2h+2`. Two adjacent half pixels at `2c` and `2c+1` therefore need `4c−1 … 4c+4`. Applying the same reasoning vertically gives a 6 × 6 depth test for the group and a 4 × 4 test for each half pixel. Both are independent of checker phase.
- On an odd axis the full size equals twice the half size minus one. The support moves by up to one pixel over the image. Shift the conservative interval by one toward the origin when its base reaches the half size. At a partial tile clamp the checker to the last real half pixel in both shaders. Use the actual ratio for ray directions and the half-grid centre for reprojection.
- Negative transmission marks missing data in the existing RGBA16F targets. Physical transmission, including clear sky at one, stays in [0, 1]. A skipped neighbour cannot widen the local clamp. Where a bilinear history footprint includes a skipped tap, substitute the current ray at each missing tap and preserve the weights of valid history. Full valid footprints keep hardware interpolation.
- [The composite](../../indra/newview/app_settings/shaders/class1/deferred/cloudsVolCompositeF.glsl) still uses the far-plane depth test and `dst * T + L`. Every visible sky pixel must have valid reconstruction support. The shader never has to interpret the negative marker in a visible pixel. Covered foreground pixels receive no cloud blend.

The ray integrator, cloud lighting and ground shadow projection, still-photo branch, avatar and transparency shaders, depth convention and viewer code stay unchanged. Intentional cloud dimming remains enabled.

## Same-driver controls

[The GPU proof](proof/cloud_edge.py) loads the prior shaders from `765c106648a5373d0c74af71f8ef767a28bd9d19` with `git show` and the candidates from disk. Both run in one OpenGL 4.6 context on a GeForce RTX 5070 Ti, NVIDIA 621.47. [The original diagnostic](evidence/cloud-edge.json) remains available. This run performs the final LEQUAL and ONE, SRC_ALPHA blend on the GPU using D24 and RGBA16F, including a foreground check. The march stub supplies radiance 0.25, transmission 0.125 and distance 2 km. The required result is 0.375 over unit sky and 1 on covered foreground.

| Test at 64 × 32 | Prior | Candidate |
|---|---:|---:|
| Cold maximum linear error | 0.15625 | 0 |
| Straight reveal, erroneous sky pixel-frames over 32 frames | 3,456 | 0 |
| Diagonal reveal, erroneous sky pixel-frames over 128 frames | 15,763 | 0 |
| Maximum linear error after 32 frames stopped | 0.05835 | 0 |
| Maximum linear error after 96 static frames from cold | 0 | 0 |
| Subpixel history patterns exceeding 1/2048 channel error | 15 of 16 | 0 of 16 |

The moving edge advances one pixel per frame with a 0.0625 m camera step. Diagonals start at each checker phase. A second test moves the history lookup by half a texel on both axes with a deliberately wide local clamp. All 16 combinations of missing history taps are exercised, including genuine clear sky at transmission one. The worst candidate difference is 1/2048 in RGBA16F and the fully missing case matches the fresh ray exactly.

An additional 2,484 candidate frames across 23 sizes cover all width and height remainders modulo four, narrow viewports down to 1 × 1, pinholes, moving diagonal slits, screen borders, no sky and all sky. Every output matched. The test rejects tracing a ray in the fully covered case and requires one ray per available group in the full-sky case.

## Cost and normal sky

A ray still serves a 2 × 2 half-resolution group. The trace now makes one to nine depth gathers, each reading four components, instead of up to 16 scalar depth fetches. Reconstruction uses one to four gathers instead of up to 16 scalar depth fetches. Both exit at the first positive group. In the fully covered case the trace may inspect 36 depth values. The fresh neighbourhood reads nine texels, saving a repeated centre fetch. Valid reprojection costs one additional alpha gather. Missing history replaces the filtered read with four explicit texel fetches. There is no new pass, allocation or texture binding.

The controlled straight sweep traced 2,112 → 2,176 rays in total, an extra two rays per frame. The sloped sweep traced 8,816 → 9,184 rays, an extra 2.875 per frame. These counts come from GPU readback of a distinguishable march result. Extra work depends on silhouette density. In a fully exposed 1920 × 1080 sky each version traces 129,600 rays per frame.

[The real-integrator probe](proof/cloud_integrator.py) adds a digest after the existing [cloud fixture](../../scripts/light/check_volumetric_clouds.py) reads its trace target. It runs the viewer-style GLSL 420 assembly with the real march, weather, noise and light inputs. The prior run substitutes only the two shader files. All 18 final all-sky trace readbacks matched byte for byte across nine weather presets and two elevations at 1920 × 1080. This comparison covers the trace output, with synthetic controlled tests above covering reconstruction and blending.

After five warmups, nine timed draws per pass gave mean sums of the three per-pass medians of 0.3591 → 0.3599 ms across those cases. The largest sums were 0.4393 → 0.4370 ms. These are isolated sky passes. The small differences do not establish a speed change or predict a viewer frame rate.

**Independent fixture failure.** Both runs exit 1 on the same assertion that default fair cumulus must have one band. The [current cloudscape](../../indra/newview/llcloudscape.h) includes a default cirrus contribution of 0.22, and the fixture reports Cu+Ci. Neither the assertion nor the sky defaults were changed. Every other check in that run passed, including cloud lighting and the overcast ground-shadow checks.

## Reproduction and limits

From the repository root in PowerShell, with the local development noise asset available, run

```powershell
$env:TEMP = $env:TMP = (Resolve-Path .fixture-tmp).Path
python -B experiments/llrender/proof/cloud_edge.py
$env:CLOUD_CHECK_NOISE = (Resolve-Path build-vc180-m1/newview/M5SunLive/RelWithDebInfo/app_settings/clouds/cloud_noise.vkcn).Path
$env:CLOUD_CHECK_SIZES = '1920x1080'
$env:CLOUD_CHECK_FRAMES = '9'
python -B experiments/llrender/proof/cloud_integrator.py --prior
python -B experiments/llrender/proof/cloud_integrator.py
```

The edge check requires the pinned commit in local Git history. The supplementary fixture prints `CLOUD_PROBE` rows with a scene name, view, SHA-256 over GL_RGBA float readback, and trace, reconstruction and composite medians in milliseconds. It preserves the fixture's original exit status.

Some repeat launches failed in the Windows test bootstrap at `wglCreateContext` or `wglMakeCurrent` (0xc0000008), before loading a shader. Those launches produced no measurements. Completed unredirected reruns of the packaged probe reproduced all 18 stored digests on each path.

For in-world qualification, orbit an opaque structure and a solid avatar silhouette under overcast volumetric clouds, stop, and compare the first visible sky pixels against the settled sky. Keep normal cloud shade enabled. Repeat with sorted and stochastic transparency to separate glass and hair. Fine physical cloud detail, subpixel geometry, animated weather, tone mapping and final AA can all change real footage. The synthetic result only rules out this particular leakage mechanism within the tested cases.
