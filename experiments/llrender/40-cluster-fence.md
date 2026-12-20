<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 40 · Protect clustered lights and require a 4.6 core display

The [signed-out build](evidence/m5-cluster-viewer.json) runs directly from
**`build-vc180-m1/newview/M5Cluster/RelWithDebInfo/vulkanstorm-m5-lod.exe`**.
The previous M5Core executable remains in its own directory. The cluster
code is shared on the experiment branch. The [mesh store](39-mesh-store.md)
is an offline test and supplies no draws to this executable.

The [first open item in the GL review](38-gl46-modernization.md) affected the
live viewer. The cluster uploader could wait a second, discard the result,
delete the fence and overwrite data still in use. The change moves admission
to the point where [the pipeline](../../indra/newview/pipeline.cpp) first
diverts an eligible light. Each selected light gets exactly one destination
for this view, even when the GPU is busy.

## Activation and capacity

The existing Slang lighting pass prewarms in `LLPipeline::init` and
`restoreGL`. It remains independent of the M5 switch. Deferred local lights
still require a positive `RenderLocalLightCount` and the existing probe
policy. Cube snapshots never use the clustered pass. The viewer keeps its
nearby-light limit, culling, spotlight handling and test for stochastic
point shadows at shadow detail above 1. Only surviving unshadowed points
are eligible. No preference, shader or shadow algorithm changed.

The [binning shader](../../indra/newview/app_settings/shaders_slang/passes/light_cluster.slang)
stops at 64 entries per cell. The old CPU limit of 1,024 uploaded lights
could therefore still lose the 65th overlapping light. One view now admits
the first 64 eligible points at most, in input order. Even if every point
overlaps every cell, all admitted points fit. **Every remaining point goes
through the existing direct renderer in the same view.** The camera outside
the volume uses its box draw. Inside the volume the ordinary fullscreen
path batches up to 16 lights. A 65-point view with a free slot gets 64
clustered and one direct. With a busy slot all 65 go direct. Capture and M5
publication report the actual route.

## Buffer lifetime

[LLClusteredLighting](../../indra/newview/llslangcluster.cpp) owns three
slots on the display context. Direct state access creates and checks four
immutable buffers before admission. Each slot contains aligned ranges for
the coherent mapped view and light uploads and the GPU-written grid and
indices. The shader-storage barrier publishes the compute results to the
fullscreen draw. A fence after the draw protects all four ranges together.

| Condition | Action |
|---|---|
| Empty or ineligible view | No fence poll or cluster dispatch. |
| Free slot | Upload the current view and issue one compute dispatch and one additive draw. |
| Pending fence | Poll once per eligible view with zero flags and zero timeout. Only `GL_ALREADY_SIGNALED` and `GL_CONDITION_SATISFIED` allow deletion and reuse. |
| Timeout | Keep the fence and data intact. Use direct lighting and retry that slot on the next eligible view. |
| Wait failure or unknown status | Keep the pending resources and use direct lighting until release. |
| Null fence after drawing | Keep this draw's contribution. Disable future cluster submissions until release to protect the unfenced slot. |
| Inadequate GL version or failed initialization | Stay on direct lighting. Clean up partial allocations and defer reinitialization until release. |

Viewport dimensions come from the current view on every submission. The
grid dimensions are fixed. Shader unload and shadow-buffer release both
reset the ring, delete pending syncs and owned objects, and clear the slot
and submission counters. Destruction and restoration use those existing
viewer hooks. Repeated release is safe.

## Regression proof and limits

Run `python -B experiments/llrender/proof/cluster_fence.py` from the repository
root on Windows. The [runner](proof/cluster_fence.py) uses the viewer's GL
and GLM includes, MSVC or MinGW, and the checkout's generated GLSL.
The [fixture](proof/cluster_fence.cpp) compiles the actual ring and extracts
the post-culling routing and dispatch sections of the viewer. It substitutes
scene inputs and direct draw queues. The clustered compute and fullscreen
programs run on a hidden GL 4.6 core debug context.

Both compilers passed on the RTX 5070 Ti. The checks cover all 3,456 cells
and their indices, a floating-point lighting readback, changing view sizes,
slot rotation, real completed fences, forced timeout and recovery, failed
wait, null fence, failed mapping and storage checks, repeated release and
restart. Unique light IDs check membership exactly once for 64, 65 and
1,025 eligible points and mixed views with 128 and 200 lights. The largest
case stresses the branch after selection, independently of viewer settings.

At 256-byte alignment the four buffers grow from 1,159,680 to 2,754,048 bytes
(+1.52 MiB). Sparse views above 64 eligible lights can pay extra box draws
and fullscreen passes even when no individual cell would overflow. Direct
lighting can also change the order of additive accumulation. The existing
programs handle grazing angles and roughness differently. Preserve both
programs and compare the same lights with a forced busy slot before
switching over in world. The fixture checks direct destinations only.
It uses synchronous readbacks and scripted
failure results. Full-scene pixel comparisons, real pressure frequency and
frame cost still need a live viewer trace. This change establishes no FPS
gain or attribution for previously observed long frames.

The upstream viewer still charges the nearby-light budget before rejecting
some candidates. It can also increment the visible-light counter twice for
spotlights. Neither that counter nor a post-culling route count measures
the number of unique lamps visible in the image. Keep the existing selection
policy separate from this change.

## Context admission

The [M5 viewer](../../indra/newview/llviewerwindow.cpp) opts in through
the existing window flags. It rejects a headless target or a configured
cap below 4.6 before creating the window. The [Win32 window](../../indra/llwindow/llwindowwin32.cpp)
still uses a temporary bootstrap for WGL pixel formats. On the strict route
it checks the creation entry point on that bootstrap and requests one 4.6
core context. Before setting the final pixel format, it filters out
multisampled and unverifiable candidates, preserving driver order for the
existing AMD swap preference. A mixed list can still supply a valid
single-sample format. The ordinary viewer keeps its version ladder and
pixel format policy.

The [profile check](../../indra/llwindow/llwindowgl46.h) examines the
current context and DC, window, draw framebuffer, version, profile,
double buffering and sample buffers. It runs on the final drawable before
GL manager and Tracy startup. The [display owner](../../indra/newview/render_extract/m5_display.cpp)
checks again before loading its device and opens before shader setup.
The signed-out run logged acceptance, GL initialization, device readiness,
shader cache initialization and first present in that order. A second blank
profile with a 4.5 cap exited with status 1 before creating the window.
It produced no shader cache or login transition.

[The WGL fixture](proof/window_admission.py) compiles the relevant viewer
branches and runs them against hidden windows. MSVC and MinGW passed two
creation and teardown cycles, shared-texture reads on a second thread,
rejection of compatibility, single-buffered and multisampled targets, wrong
RC/DC and offscreen framebuffer checks, injected creation and activation
failures, and ordinary viewer fallback. Worker creation failure leaves the
main window intact. These tests do not cover recovery from a real driver
reset, viewer worker activation failure or SDL startup.

## Viewer checks

The Windows Tracy RelWithDebInfo build preserved the control executable
and staged runtime, including all 256 pinned shader assets. Cold and warm
Stochastic startup and the Legacy bypass exited cleanly. The device reported
four surface generations and retired ten objects through two requested
sizes and a return to the first size. Windows provided no usable client
pixels for that check. The unchanged M5Core executable experienced the
same capture failure on all three sizes in a fresh control run. No
account was used.

To reproduce with the configured M1 dependencies, use
[`m5_core.py`](proof/m5_core.py) with `--cluster` before each action, in
order `stage`, `contracts`, `build`, `shadow-modes`, `smoke`, `record`.
The contracts include the standalone proof, current-pose palette, texture
state, MDI arena and stochastic measurement tests. Run from the repository
root with the include path set as in [Chapter 38](38-gl46-modernization.md).
