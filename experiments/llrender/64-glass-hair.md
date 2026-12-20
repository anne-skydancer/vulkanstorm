<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 64 · Detail behind glass and grain in hair

[Local replay](proof/alpha_clip_controls.py) · [Aggregate measurements](evidence/alpha-clip-controls.json) · [Earlier stair checks](51-stochastic-quality.md)

The paintings soften and sharpen again behind the stair glass. A highlighted lock of hair shows rapidly changing fine speckles even against grass. A third effect, a stepped fringe against the sky, extends to the shoulder. These need separate controls.

All three 20 December recordings predate `7a35001cb2c` and `fd1f9200470`. The time of 151626 aligns with the [M5SunLive session](evidence/m5-sun-live-appearance-world.json). The log identifies the staged directory and cannot attest the running image hash. Treat the clips as a baseline for [cloud silhouettes](54-cloud-edges.md) and [transparent edges](55-transparent-edges.md). They cannot establish a regression in the later code. The owner reports the painting and hair defects disappear with regular alpha. The sampled intervals contain no matched mode switch.

## Paintings

Compare the same registered patch across each pair of windows. Values are median detail RMS in decoded 8-bit luma units. The exposed and covered patches on the lower painting show different parts of that painting. Each serves as its own temporal reference.

| Clip | Early → late, seconds | Behind glass | Control |
|---|---|---|---|
| 093634 | 24.97–25.07 → 25.70–26.00 | Lower 10.00 → 16.47, middle 10.53 → 14.32 | Exposed 22.39 → 22.49 |
| 093634 | 27.47–27.57 → 28.20–28.40 | Lower 12.17 → 6.64, middle 17.73 → 9.43 | Exposed 27.07 → 26.86 |
| 094258 | 15.70–15.83 → 16.10–16.43 | Blue 7.42 → 4.73, middle 14.41 → 7.35 | Bracket 5.87 → 5.92 |
| 094258 | 19.97–20.23 → 21.10–22.00 | Blue left 8.00 → 4.97, middle 10.49 → 6.72 | Bolt 8.69 → 8.79 |

At 27.47–28.40, the two covered patches lose 45–47% of their detail while their mean luma changes by less than 0.3. Blurring the early image with a 5 × 5 box improves the prediction of the late image in both patches. RMS error falls from 7.50 to 4.65 and 9.71 to 7.27. The same blur worsens the exposed patch from 5.59 to 16.42. In the earlier recovery window it also worsens both covered patches. The change can go either way as the camera settles. A uniform brightness flash would not explain these measurements.

The blue and middle patches at 16.10–16.43 also show median frame-to-frame changes in fine detail of 1.81 and 2.14, against 0.00 on the step bracket. All three choose zero whole-pixel translation in this late window. The pointer crosses parts of the art at other times. The chosen crops avoid the obvious crossings.

## Hair and silhouette in 151626

At **18.87–20.00 seconds**, a 32 × 32 patch at (23, 173) on the screen-left highlight has a median change in fine detail of **10.15**. A larger 64 × 64 area gives 7.14. Adjacent hair gives 3.03, dark hair 1.11, forehead 0.42 and grass 0.00. Even choosing the lowest error over all 81 integer shifts within four pixels on each axis gives 8.41 on the highlight, exceeding 7 in 28 of 34 pairs. From frame 568 to 569 its mean changes only from 41.58 to 41.62. Fine detail changes by at least 12 levels at 193 of 1,024 pixels, versus 20 on adjacent hair and zero on the forehead.

At **27.60–28.03** and **30.20–31.13** a blue fringe follows the sky-facing silhouette, including the dark sleeve. On the left, 457 of 1,103 eligible row observations in the first interval and 1,016 of 2,644 in the second show a 4–9 pixel band. Of these, 406 and 847 begin at horizontal coordinates with remainder 3 when divided by 4. The right edge shows only 16 of 1,124 and 178 of 2,641. The four-pixel spacing motivates a cloud-only control with an opaque moving silhouette. It does not identify a particular pass or rule out encoding effects.

## Changing only the drawing path of the painting

The [GPU test](proof/glass_painting.py) compares three-pixel stripes behind uniform glass with a sorted RGBA32F reference at each camera position. It holds for 24 frames, pans half a pixel per frame for 12 frames with known reprojection, then stops for 32 frames. The pattern is either drawn into the opaque destination or submitted as blended geometry with opacity 1. Both should look alike. [Measurements](evidence/glass-painting.json) include 0.98 opacity, controls without panes and the unfiltered result.

The opaque destination kept 99.7% of the subtle pattern's contrast behind one pane over the final eight frames, with zero frame-to-frame change. On the blended path the strong pattern kept only **32.0%** during the last four moving frames. Bypassing the final spatial smoothing alone gave 32.0%. Bypassing both spatial and temporal filtering gave 99.8%. Once the camera stopped, the current result recovered to 40%, 60%, 77%, 92% and 99.5% at frames 1, 4, 8, 16 and 32. Even accurate motion cannot prevent all detail loss from resampling history.

| Subtle pattern on blended geometry, last eight stopped frames | Current | Skip spatial smoothing | Skip both filters |
|---|---:|---:|---:|
| One pane | 83.0% | 95.4% | 98.9% |
| Two panes | 57.3% | 96.2% | 100.0% |

Spatial smoothing also suppresses low-contrast detail once stationary. Removing both filters increased the two-pane frame-to-frame RMS from 0.0021 to 0.0183 in linear RGB. A global bypass would trade sharpness for substantially more grain. These tests reproduce a mechanism. The recordings do not identify which path drew the paintings. Check the actual material and draw route first, including fully opaque texels on blended faces, and keep moving hair as an independent noise control.

Run `python -B experiments/llrender/proof/glass_painting.py` to repeat the GPU comparison. Its shader variants exist only in the test.

## Replay and limits

Run `python -B experiments/llrender/proof/alpha_clip_controls.py <093634.mp4> <094258.mp4> <151626.mp4>` with three explicit local paths, Python 3.11+, NumPy and FFmpeg. The default checks the committed aggregate. `--record` refreshes it. SHA-256 pins each input. Only selected ranges are decoded, with no audio, frame files or local paths in the output.

- Native 30 Hz frame numbers are zero-based and inclusive. Painting patches use decoded Y and approximate integer registration against the indicated anchor. A four-pixel grid over ±24 pixels with local refinement minimizes mean absolute difference on every other pixel in each axis. Detail is the RMS difference from the mean of four axial neighbours three pixels away. The prediction check compares time averages with an eight-pixel border removed and fits gain and offset separately.
- Fine detail uses one-pixel neighbours and RMS of successive residual differences, retaining duplicate video frames. Hair uses decoded RGB weighted by 0.2126, 0.7152 and 0.0722. Compare within a clip. Compression, camera rotation, subpixel motion, material identity and render timing remain unresolved.
- For rows 190–290, scan from each side to the first green value below 72 at distance 21–249, requiring green below 75 three and six pixels farther in. The exterior background median at distances 12–20 must exceed 165. Count consecutive exterior pixels more than 38 below that median and exclude widths reaching the ten-pixel cap. Rows can include hair as well as clothing and repeat across frames.
- In a controlled replay, hold texture residency, camera path, illumination and final antialiasing fixed. Compare sorted with stochastic alpha, then freeze only the stochastic mask phase. Record the current and resolved colour, layer depth, history weight and rejection reason. Repeat with a fixed pose before introducing joint motion. This separates sampled grain, reprojection and filtering without using a recording to infer shader state.
