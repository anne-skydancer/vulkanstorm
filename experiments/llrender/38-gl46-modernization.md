<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 38 · OpenGL 4.6 core modernization

[Cutover ledger](23-cutover.md) · [Device](gl46/device.h) · [Texture controls](proof/texture_units_test.cpp) · [Lighting replay](proof/texture_replay.py)

The Windows M5 display checks for OpenGL 4.6 core, a double-buffered window and a single-sample default framebuffer. It owns presentation and one live stochastic measurement pass. Most world and UI draws still run through the viewer. Keep all [31 qualification boundaries](23-cutover.md) open until their individual scenarios pass.

The [signed-out candidate](evidence/m5-core-viewer.json) runs directly from **`build-vc180-m1/newview/M5Core/RelWithDebInfo/vulkanstorm-m5-lod.exe`**. The M5 display selector requires this basename. The previous binary remains in the separate `M5Lod` directory. The [mesh vertex proof](37-mesh-vertex.md) is offline and is absent from both binaries.

## What changed

* **Live stochastic bridge.** [AlphaMeasure](gl46/alpha_measure.h) borrows four units on the current display context. Indexed queries snapshot the exact 2D and multisample targets and samplers. A single multi-bind installs the images. A comparison sampler left by an earlier pass cannot affect scene depth. Restoration preserves the caller's other targets, active unit, program and VAO. No binding cache survives a borrow. The generated Slang shader, eight samples, temporal blend and Legacy route stay unchanged.
* **Device and replay submission.** [Device](gl46/device.h) and [RasterQueue](gl46/raster.h) submit consecutive units in stack batches of up to 16. The device checks the full list against the fragment stage limit first. [MixedQueue](gl46/mixed_queue.h) and its [lamp executor](gl46/lamp_queue.h) group material maps, G-buffer reads, packet inputs and accumulation inputs while keeping the lighting slots between the G-buffer ranges intact. These queues run in the replay harness. They do not yet replace the viewer's world pass.
* **Current poses.** [The viewer skin palette ring](../../indra/newview/llskinpalettessbo.cpp) polls once with zero timeout on reuse. A pending fence keeps its slice. [Draw submission](../../indra/newview/lldrawpool.cpp) sends the current pose through uniforms for that display. A wait failure or missing fence disables ring writes until release. [Scripted GL responses](proof/skin_palette_wait.py) exercise the ring and caller.
* **Object alignment.** [Align](../../indra/newview/qtoolalign.cpp) preserves the two flush boundaries, blend and depth behavior while dropping the obsolete alpha-test capability. Enabling or disabling that capability on the tested core driver raised `GL_INVALID_ENUM`. The overlay still needs visual exercise in world.

### Why a zero name matters

Both `glBindTextures` and `glBindTextureUnit` clear **every** target on a unit when the texture name is zero. A missing owned material map deliberately clears its unit. Borrowing one target from LLRender is different. If a borrowed target was empty, restoration uses the target-specific core call `glBindTexture(target,0)` and restores the active unit. The fully occupied case never switches active units. The test deliberately destroys a cube map binding with a zero-name multi-bind before checking that the bridge preserves the corresponding binding under every tested mask.

The table counts texture and sampler binding calls by construction for these particular cases. It excludes state queries, active-unit selection, program and VAO changes and draws.

| Submission | Before | Now |
|---|---:|---:|
| Live four occupied targets, default samplers, install and restore | 8 | 2 |
| Live four occupied targets, four foreign samplers, install and restore | 16 | 4 |
| Live four empty targets, default samplers, install and restore | 8 | 5 |
| Owned pass with 16 samples and sampler resets | 32 | 2 |
| Replay material with four maps | 4 | 1 |
| Replay G-buffer with a gap for lamp slots | 6 | 2 |
| Replay reset of 13 sampler bindings | 13 | 1 |

These are dispatch reductions. Driver CPU cost, GPU time and moving frame rate require paired in-world measurements.

## Driver checks

Windows, RTX 5070 Ti, NVIDIA 621.47, debug core 4.6. No AMD or Linux result.

* The state control covered 256 combinations of occupied image and sampler masks, foreign cube maps, rejected missing images and nine owned lengths through 33 units. The live measurement differential compared 90,848 pixels across five extents and two initial states. Both RGBA16F outputs and the R8 mask matched bit for bit.
* [The palette check](proof/skin_palette_wait.py) compiles the ring and its draw-pool caller with injected GL results. Two consecutive busy displays kept the same fence and preserved all 48 MiB. Both signal statuses, capacity, failed mapping, failed wait, null fence, release and recovery are covered. On the driver, 16,384 rigged vertices agreed bit for bit with current-pose uniforms and SSBOs on main and shadow routes. A stale-pose control moved every position. The ring is shared viewer code on this branch. This establishes a potential stall and a safe fallback in the tests. It cannot attribute a recorded stall to the old wait.
* The Tracy-enabled RelWithDebInfo build staged 24,571 runtime files and verified all 256 shader assets against the resident pins. Cold and warm Stochastic and a separate Legacy control exited cleanly with zero log or binary-load errors. The isolated resize run reached 1280 × 800, then 1024 × 768 and back, and shut down with four surface generations retired through the display timeline. All starts used blank profiles. No world draws ran.
* The M3 control ran 21 frames with each of coherent and explicit-flush mapping across 20 taps. No point coverage, part ID, HUD or shadow-depth change was observed. The shadow comparison covered 5,505,024 samples per mapping.
* The mixed room used public geometry and six complete recorded wearer poses. Each case compared 288 images per mapping. The new [comparison](proof/texture_replay.py) matched historical deterministic outputs, controls and shader hashes while allowing changes in the listed submission headers and excluding timings. The historical receipts retain their original source fingerprints.
* The lamp control passed all six public 24-light variants and the independent, resident and pressure cases for 305 recorded light apertures. The resident route retained all fixed faces during the 32 measured displays. The largest absolute HDR difference from independent drawing was 0.00000620. The largest scaled occlusion difference was 0.000000729. Both grouped modes preserved the [original error bounds and full-avatar comparisons](27-lamp-batches.md).

From the repository root, with the configured Windows M1 dependencies and the existing Slang and MSVC toolchain, run

```powershell
$p = 'experiments/llrender/proof'
$env:RENDER_GL_INCLUDE = (Resolve-Path 'build-vc180-m1/packages/include').Path
python -B "$p/m5_core.py" contracts
python -B "$p/scene_replay.py"
python -B "$p/texture_replay.py"
```

For the optional recorded replay, add `--room reports/llrender/observations/20261218-183044-room` to the final command on the capture machine. This also needs all four original M1LT sources. The replay uses recorded apertures and wearer poses with synthetic placement and materials. It cannot establish live frame rate or visual acceptance.

For an isolated build with the same dependencies, run [m5_core.py](proof/m5_core.py) with `stage`, `contracts`, `build`, `shadow-modes`, `smoke` and `record` in order. The harness checks the accepted executable, shader inventory and timestamps of the affected translation units. The last three steps require the Windows desktop and the login checks remain signed out. The runtime copy, object cache, captures and profiles stay local.

## Remaining work in priority order

1. **Protect in-flight writes.** [The optional clustered-light uploader](../../indra/newview/llslangcluster.cpp) still discards the result of a one-second fence wait. Choose the fallback before routing lights, keep pending slices intact and exercise failure, timeout and shutdown. Test every lamp contribution exactly once on both routes.
2. **Admit the profile before GL consumers.** [Viewer startup](../../indra/newview/llviewerwindow.cpp) calls `setShaders` before the initial M5 display check. [The shader manager](../../indra/newview/llviewershadermgr.cpp) returns early if the pipeline is uninitialized. Both observed Stochastic logs showed M5 ready before shader cache initialization. The [Win32](../../indra/llwindow/llwindowwin32.cpp) and [SDL](../../indra/llwindow/llwindowsdl2.cpp) context ladders can still negotiate lower versions. Verify a strict 4.6 floor before shader or worker startup in the new renderer, including recreation, failed admission, reset and owner-thread teardown.
3. **Move complete passes behind the device.** Replace [LLRender flush and texture state](../../indra/llrender/llrender.cpp) and [LLVertexBuffer format and draw setup](../../indra/llrender/llvertexbuffer.cpp) with immutable geometry ranges, explicit sample slots and ordered indirect batches. The current borrowed pass still needs indexed state queries until the surrounding render passes share one owner. Stress poisoning, exact transforms, camera motion, full-avatar continuity, clipping and painter order. Measure the main thread and GPU at the integrated frame boundary.
4. **Retire compatibility paths with a reachability check.** The [client texture reset](../../indra/llrender/llgl.cpp) and [byte face colour overload](../../indra/newview/lldrawpool.cpp) have no direct consumers in the current scan. The [joint mesh](../../indra/newview/llviewerjointmesh.cpp) passes zero shininess to the fixed-function specular guard. [Postprocessing](../../indra/llrender/llpostprocess.cpp) guards attribute stacks by profile. [Image residency](../../indra/llrender/llimagegl.cpp) polls in the debug-miss branch. Remove these paths or replace their semantics, then repeat the call inventory and exercise image-worker shutdown, overlay tools, media and UI.
