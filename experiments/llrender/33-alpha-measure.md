<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 33 · M5.3 stochastic measurement in the main view

[Design index](README.md) · [Device and presentation](30-viewer-device.md) · [Build and controls](evidence/m5-alpha.json) · [Resident timing](evidence/m5-alpha-baseline.json)

Start **`build-vc180-m1/newview/M5/RelWithDebInfo/vulkanstorm-m5-alpha.exe`** directly. Keep that filename. The [display adapter](../../indra/newview/render_extract/m5_display.cpp) selects M5 before window creation. The accepted executable remains `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-resident.exe`. The two earlier M5 builds are separate controls.

## Where the image changes hands

[The viewer](../../indra/newview/pipeline.cpp#L8722) selects a single producer inside the existing temporal transparency resolve. On the main render target in M5, [AlphaMeasure](gl46/alpha_measure.h) takes over the measurement draw. It renders a full-screen triangle from the vertex ID with an empty VAO. The [Slang program](shaders/alpha_measure.slang) averages the accumulated colour and alpha, estimates grain, resolves total opacity, separates layer depths from uncovered opaque samples and marks pixels with any contribution, including glow. The existing blend reads the three textures immediately. The same history and composite passes still determine the final image.

The framebuffer, viewport, colour mask, depth, culling and blending remain under the enclosing resolve. The device borrows four textures on that context for one draw. No texture name survives the call. The pass restores program, VAO, active unit, individually affected texture targets and samplers, including an initially empty target beside a live one. The program retires against the next submission. There is no extra per-draw fence, CPU readback or compute dispatch.

The existing renderer retains all other views and the original program for control builds. The existing availability and history checks still apply. Sorted transparency and the non-temporal path bypass the measurement draw. Shadow selection is independent of transparency. The floor transforms, point and projector shaders, 512 × 512 shadow interiors, four-read smoothing, composite avatar caster and Legacy shadow mode are unchanged. The [arena](31-static-arena.md) continues to inspect geometry privately. Its flat pass cannot replace material draws.

## Evidence

* The [generator](proof/alpha_measure.py) validates the embedded GLSL 460 and shader interfaces and checks SPIR-V. The viewer compiles its program on the window's GL 4.6 context. All 256 staged shader files match the resident pin.
* The [GPU comparison](proof/alpha_measure_test.cpp) runs the existing viewer fragment source and the actual device pass on the same inputs. Eight samples per pixel carry RGBA16F accumulated colour, RG16F transmission and glow, and D24 depth. A single-sample D24 texture supplies opaque depth. The test covers empty and partial coverage, glow alone, near-equal depths, bright and negative inputs, NaNs, infinities and two prior binding configurations. On the RTX 5070 Ti with driver 621.47, 90,848 pixel comparisons across five sizes matched bit for bit in both RGBA16F outputs and the R8 mask. The reference is a Vulkanstorm extension. Firestorm 7.2.5 does not define this effect.
* Signed-out cold and warm starts, Legacy bypass, resize and teardown passed. In the first three comparisons, 1280 × 800, 1024 × 768 and 1280 × 800 again, one pixel differed by one code value. In a separate longer run the resident welcome panel was blank or dark while M5 showed its contents. Outside that panel and the caret, the same single-pixel difference remained. The panel has varied between launches in both builds. Its cause is open. All signed-out reports show zero world and measurement draws.
* The [resident trace split](proof/m5_alpha_profile.py) found all nine ordered scopes in 545 of 546 complete CPU frames. The last frame had no matching stochastic GPU zones. The five outer scopes averaged 16.478 ms GPU in total. Accumulation took 9.269 ms, total alpha 3.338 ms and depth 2.844 ms. Measurement took 0.477 ms inside the 0.713 ms composite. Nested zones are included in their parents. These timings describe the accepted resident visit only.

## Live check

The [first signed-in visit and separate trace](34-frame-stalls.md) exercise this path. Stalls, missing texture metadata and visual equivalence remain open. The following criteria also apply to subsequent visits.

Let the venue load fully, then take a normal walk. No timed route or user capture is required. Check the first `M5 stochastic measure` marker and the final `measured` counter, compare the ordered alpha streams, inspect missing and rejected draws and check private MDI coverage, source counts and reuse. Treat a missing stage, multiple views, a busy query and a clipped batch separately. Inspect transparency on hair, clothing and glass as well as the entire avatar, ground, projector and point shadows. A signed-in run is required before replacing more live producers.

Use the [runner sequence](30-viewer-device.md#repeat-the-local-checks) to build and verify this revision. After deliberate shader changes regenerate with `python -B experiments/llrender/proof/alpha_measure.py --generate`. Normal checks fail on stale generated text. For an M5 profile, use the Tracy exports listed in [the profile reader](proof/m5_alpha_profile.py), including CPU zones containing `M5 `. The reader verifies that the new CPU marker is inside the measurement scope and excludes incomplete sets. Inspect frame intervals, CPU extraction, publication and presentation separately. The next performance target is repeated work in the three geometry passes, subject to complete state and ordered-coverage evidence.
