<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 30 · M5 viewer presentation and scene submission

This chapter records the first M5 build at `0afb349f1b6`. The current runner follows the latest candidate in the [design index](README.md).

[Design index](README.md) · [Cutover ledger](23-cutover.md) · [Signed-out results](evidence/m5-viewer.json)

The Windows test executable is `build-vc180-m1/newview/M5/RelWithDebInfo/vulkanstorm-m5.exe`. Run it directly. The accepted Monarch’s build remains at `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-resident.exe`. Keep their names and separate runtime directories. This experiment selects its behavior from its filename before creating the window. It needs no launcher, environment switch or change to Preferences.

## M5.1 · Device on the viewer window

The [display adapter](../../indra/newview/render_extract/m5_display.cpp) borrows the window's current WGL context and DC. It requires OpenGL 4.6 core, double buffering and a single-sample window. The platform retains context creation, the initial window clear, swap interval, platform swap and Tracy collection. A missing capability, foreign context, unbalanced target or device error logs an M5 failure and stops the candidate. Start the resident executable separately to return to the accepted build. Automatic context recovery remains open.

The [window surface](gl46/window_surface.h) allocates RGBA8 and D32F images from the real device. Startup, resize and normal frames render into this target. The outermost [target pop](../../indra/llrender/llrendertarget.cpp) restores the display target and its color attachment, including after nested UI draws. The existing passes retain their GL state manager while they produce the image. Only the device copies the completed display color to the native back buffer. The copy bypasses per-viewport scissor and sRGB conversion, then restores state before the platform swap.

The device timeline covers both attachment writes and the transfer read. Reacquiring a skipped frame fences its work without presenting it. Resizing keeps the previous target until replacement succeeds and bounds the number of obsolete generations to one. The device drains before the display context goes away. Upload threads retain their existing shared contexts. The window target is thread-local and never installed on an upload context. Scratch-target snapshots retain their own target and suppress presentation. Tiled snapshots, shutdown during streaming, device loss on real hardware and auxiliary views still need live qualification.

## M5.2 · What crosses the boundary

* [World lists](../../indra/newview/render_extract/m5_world.cpp) read already-sorted main-view render maps after deferred geometry. The [immutable frame](adapters/live_world.h) carries ranges, transforms, materials, texture slots, pose rows, ordered light candidates and projected face layouts. Equal adjacent state can share a batch. A stale or missing palette makes a rigged range pending. No new spatial traversal or posing pass is needed. The five light selection paths preserve existing ordering and projector cookie boundaries.
* Lamp and draw counts describe candidates. Final draw suppression, directly uploaded glTF primitives, classic avatar body pools and independently animated child attachments need further coverage. The frame holds display-local buffer identities and one bounded copy of real geometry. The full scene still needs durable resource leases. Texture names are observations scoped to this display. They cannot establish content equality across displays or certify all filtered mips. The adapters avoid reading mutable dimensions and mip metadata while workers can change them.
* [Ordered alpha](../../indra/newview/render_extract/m5_alpha.cpp) observes submitted LLDrawInfo ranges after palette acceptance. It checks all three stochastic streams against the first and records residual effects separately. It rejects a mismatched plan in full. Direct scene-manager glTF draws, glow-only redraws and depth restoration are separate paths. Every original draw remains enabled. The [offline omission rules](29-alpha-work.md) require stronger texture and depth evidence.
* [Indexed geometry](gl46/geometry_check.h) takes the first complete, eligible rigid range and samples again every 300 world displays. It requires a readable CPU mirror, at most 4,096 positions and 12,288 U16 indices. It rebases indices, publishes positions and three transforms through the persistent ring and draws to a private 256 × 144 image with a [Slang program](shaders/window_geometry.slang) compiled to GLSL 460. A delayed samples-passed query measures rasterization. A clipped or subpixel range can legitimately produce zero samples. This test does not alter visible geometry or shadow maps.

M5.3 must make the new scene submission produce a visible world pass. It will need versioned GPU buffer and image ownership, shader variants and direct comparisons against the current producer. Keep the existing transform, alpha, composite avatar, 512 interior, eight-sample coverage, four-read smoothing and Legacy paths as controls.

## What was observed

The [receipt](evidence/m5-viewer.json) covers a Tracy-enabled RelWithDebInfo build on Windows. The stage matched all 24,571 runtime files, including 256 shader files. Both cold and warm starts loaded the expected point, spot, multispot and resident backing paths. A separate Legacy start bypassed the proxy and resident paths. All starts used blank profiles or settings produced by the isolated runs.

Two signed-out comparisons used 1280 × 800, 1024 × 768 and 1280 × 800 again, first waiting three seconds and then eight seconds after each resize. Each M5 run produced four generations including the initial window, retired eight images and one program, and exited cleanly. The receipt includes every RGB difference. The embedded welcome panel matched exactly on two captures. On the other four the resident panel was blank or dark while M5 showed the page. Timing alone did not resolve this difference. The cause remains open. Outside the panel and blinking caret, the same single pixel at the button edge differed by one blue code value per capture. The panel and caret coordinates apply only to this test skin, scale and extents.

The native surface test checked 505 back-buffer pixels, three swaps, seven submissions, a failed resize, skipped frames, and six image retirements. The indexed draw control produced 9,216 samples for the visible quad and zero for the clipped control with both coherent and explicitly flushed mappings. It exercised the largest upload and checked GL state restoration. The M3 and M4 replays matched the saved image results. The [mixed replay](26-mixed-world.md) also matched its public and six-pose controls with both mappings. These runs establish no in-world frame time.

## First live run

Log in normally and let the scene load. The viewer writes aggregate counts to its regular log. No prescribed route, screen recording or manual data export is needed. Check `M5 world`, `M5 ordered alpha`, `M5 raster` and `M5 device closed` alongside the existing shadow startup markers. Inspect pending and rejected ranges before using the plan to replace any draw. Check the full moving avatar, attachments, point and projector shadows, and the floor. Capture Tracy after loading and compare extraction, lighting, transparency and presentation cost against the accepted baseline. Owner acceptance and a Release in-world run remain separate gates.

## Repeat the local checks

Use the configured Autobuild x64 development tree, accepted staged runtime, Visual Studio, Python with NumPy and Pillow, the existing capture helper and the Slang and Vulkan SDK tools. From the repository root run

```powershell
$runner = 'experiments/llrender/proof/m5_viewer.py'
python -B $runner --stage
python -B $runner --contracts
python -B $runner --build
python -B $runner --smoke
python -B $runner --shadow-modes
python -B $runner --compare-login
python -B $runner --compare-settled
python -B experiments/llrender/proof/m5_stall_check.py
python -B $runner --record
```

The [runner](proof/m5_viewer.py) builds the affected library and viewer against the existing dependency tree. The [link settings](proof/m5.targets) confine the executable, symbols and inherited shader copies to the [current isolated M5 stage](34-frame-stalls.md). The controlled delay runs only in the signed-out stall check. Regenerate the embedded check program with `python -B experiments/llrender/proof/window_geometry.py --generate` only after a deliberate source change. Normal contract checks require the checked-in program to match regeneration. Scratch profiles and captures stay under `.fixture-tmp/m01`. Only aggregate evidence belongs in source control.
