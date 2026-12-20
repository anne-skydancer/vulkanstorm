<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 55 · Transparent edges against sky and walls

[Design index](README.md) · [Chapter 51](51-stochastic-quality.md) · [GPU evidence](evidence/transparent-edges.json)

In the Chapter 51 test, an empty sky pixel beside a transparent pane could erase all of the pane's history during a one-pixel camera shift. The corrected resolve produced identical colour, total alpha and history weights for sky and wall across **10,240 pixel pairs**. A real second layer moving 0.75 pixels relative to the first still removed all history.

## What identifies a layer

The [viewer measurement](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticCurrentF.glsl) and [M5 Slang measurement](shaders/alpha_measure.slang) use the existing depth test against opaque scene depth. A sample qualifies when its window depth is less than the opaque depth minus 0.00001. If the nearest sample passes that test, the auxiliary alpha channel stores one minus the farthest qualifying sample depth. Otherwise it stores zero. Even the farthest qualifying sample has a positive stored value. A winner at window depth zero stores one.

The draw mask remains independent. Glow and accumulated colour can exist without a depth winner. Empty pixels still clear history. A drawn centre without a usable depth interval keeps its current colour and total alpha. The [transparent resolve](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticResolveF.glsl) still uses all finite colours, including empty black neighbours, for the 3 × 3 clamp. Only finite colours with positive accumulated alpha and an ordered, positive depth interval contribute to the parallax test. This also excludes empty pixels whose individual opaque lane depths vary on a slope.

The two measurements and the resolve must be deployed together. The [composite](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticCompositeF.glsl) consumes only grain and total alpha from this target. The formats, sample count, texture bindings, number of reads, colour correction, smoothing, shared shadow utility and curved-surface depth expansion stay unchanged. There is no new GPU timing claim.

## Driver checks

The [edge proof](proof/alpha_history_edge.py) compiles the original programs from commit `95ee91a4720` and both current paths on the same driver. It seeds eight D24 depth lanes plus colour and transmission at 64 × 32, then runs the actual measurement and resolve over a controlled previous frame. Only the empty neighbour depth changes between the wall and sky shots. The two half-opacity panes have window depths 0.9375 and 0.9384765625. Their relative displacement reaches only 1/64 pixel.

| Near shift in pixels | Old sky rejection | Old wall rejection | Corrected sky and wall rejection |
| ---: | ---: | ---: | ---: |
| 0 | 0% | 0% | 0% |
| 0.25 | 0% | 0% | 0% |
| 0.5 | 50% | 0% | 0% |
| 0.75 | 100% | 0% | 0% |
| 1 | 100% | 0% | 0% |

The original changed 96 pixel pairs. At one pixel the edge red channel changed from 0.45605 over the wall to 0.5 over sky. Both now give 0.45605 before smoothing. The corrected programs also passed these controls.

* Moving the second pane to depth 0.984375 produced rejection weights of 0, 0.25 and 1 at relative displacements of 0, 0.375 and 0.75 pixels.
* A neighbouring pane of opacity 0.001 winning just one lane still triggered rejection. This included a depth of 0.99998. Glow alone, faint colour without a winning lane and an empty sloped pixel did not.
* A newly exposed background, changed alpha, reset history, invalid projections and non-finite prior colour or alpha kept the current colour. Corrupt neighbour depths and non-finite neighbour colour did not enter the depth reduction.
* With a black history sample, the edge red value was 0.0625 and the interior 0.43774. This checks that the colour clamp still includes empty neighbours.

The [measurement differential](proof/alpha_measure_test.cpp) compared both RGBA16F outputs and the R8 mask for five sizes and two initial GL states, including single-pixel and odd dimensions. All 90,848 pixel comparisons matched bit for bit. Dedicated controls include near-plane depth zero and faint contributions on either side of the existing opaque tolerance.

## Precision and residual grain

The [stochastic suite](../../scripts/perf/test_alpha_stochastic.py) previously used the fixed eye-space transform as its own negative control. On this driver the control moved depth by zero steps at 0.3 m. The test now deliberately uses the host's pre-multiplied float32 matrix for that control alone. The nine live vertex variants still produced bit-identical clip positions for static and skinned geometry across the tested distances. At 1 m the negative control changed depth by up to 262 D24 steps for static geometry and 155 for skinned geometry. All 88 cases passed with the original assertions.

The [glass convergence test](proof/glass_convergence.py) reproduced [Chapter 51's stationary results](evidence/glass-convergence.json). Over the final 32 frames the linear RGB RMS change was zero for one pane and three matching panes, 0.0000624 for a contrasting pair, 0.001033 for three contrasting panes and 0.001466 for the high-contrast case. Preserving edge history leaves this interior noise floor unchanged.

These are offscreen observations on an RTX 5070 Ti with NVIDIA 621.47. The depth test retains the viewer's tolerance against pixel-centre opaque depth. The filter reprojects camera motion only. An independently moving rig with unchanged opacity can still leave trails. Filmed silhouettes also include clouds, shading and final antialiasing that the edge proof does not simulate.

## What remains inside textured glass

The [textured glass proof](proof/glass_texture.py) compared three full-screen panes with red, green and blue patterns of 7, 11 and 5 pixel periods against sorted blending in RGBA32F. The opacities were 0.2, 0.4 and 0.5. After 96 stationary frames, the pattern moved one pixel right per frame for 32 frames. The test follows the same 80 × 24 interior patch, excluding all silhouettes and newly visible pixels. The [aggregate](evidence/glass-texture.json) gives per-channel linear RGB errors. The step measures the RMS change in error between frames. Contrast measures how much of the sorted pattern survives at the correct position, with 100% ideal.

| Minimum current weight | Last 32 still frames, step | Still RMSE | Camera pan RMSE | Camera contrast | Object motion RMSE | Object contrast |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1/2 | 0.008874 | 0.007864 | 0.008698 | 99.69% | 0.03528 | 74.21% |
| 1/4 | 0.003991 | 0.004786 | 0.005610 | 99.85% | 0.05554 | 49.77% |
| **1/8** | **0.001921** | **0.003180** | **0.003776** | **99.89%** | **0.06981** | **31.14%** |
| 1/16 | 0.000982 | 0.002271 | 0.002602 | 99.95% | 0.07721 | 23.17% |
| 1/32 | 0.000566 | 0.002348 | 0.002023 | 100.03% | 0.08176 | 19.52% |

With the current 1/8 floor, widening every floating-point render target to 32 bits changed the stationary step by less than 0.4%, to 0.001915. Four samples almost doubled it to 0.003765. Invalidating history every frame raised it to 0.02248. Repeating the same sampling phase eliminated the stationary step while leaving 4.9 times as much error in the stationary image. The changing samples explain the residual grain in this fixture.

The motion columns use identical geometry, textures and sampling phases. The camera case has exact reprojection. In the object case the camera stays still, so the history comes from a different part of the pattern. All three layers move together and preserve total alpha. The existing alpha and parallax tests have no displacement signal here. This accounts for the large contrast loss even with the edge fix. A global increase in history retention would deepen those trails. A useful next test would supply the previous surface position and reject history when different layers disagree on motion. No runtime weight, sample count or format changed in this study.

## Reproduce

From the repository root on Windows with the existing M5 toolchain, run the following. The generated measurement must match its Slang source before the driver comparisons.

~~~powershell
python -B experiments/llrender/proof/alpha_measure.py
python -B experiments/llrender/proof/alpha_history_edge.py
python -B experiments/llrender/proof/glass_convergence.py
python -B experiments/llrender/proof/glass_texture.py
python -B scripts/perf/test_alpha_stochastic.py
~~~

The native differential is part of [M5 contracts](proof/m5_contracts.cmd). Pass `--record` to the edge or textured glass proof to refresh its aggregate. Chapter 51's original failure evidence remains separate.
