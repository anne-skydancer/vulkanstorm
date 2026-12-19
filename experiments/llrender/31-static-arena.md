<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 31 · M5 static geometry and indirect submission

[Design index](README.md) · [Window device](30-viewer-device.md) · [Arena viewer receipt](evidence/m5-arena.json)

The Windows arena build runs directly as `build-vc180-m1/newview/M5/RelWithDebInfo/vulkanstorm-m5-arena.exe`. The accepted resident and first M5 executables keep their original names and hashes.

## What the viewer submits

The [main-view extractor](../../indra/newview/render_extract/m5_world.cpp) counts eligible static draw records, distinct source buffers and changes of source in their filtered order. It recognizes inactive world geometry by the identity of the region matrix, checks LLFace position and U16 index mirrors, and excludes masks, weights, rigs, avatars and attachments. A matching matrix value alone cannot admit a moving object. The source change count describes candidates. A state cache can skip binds, and intervening passes can add more.

The [adapter](adapters/live_world.h) samples two consecutive world displays in each block of 300. It first seeks distinct buffers and then fills spare capacity in draw order. It admits up to 64 complete draws, 32,768 positions and 98,304 indices. A draw is bounded to 4,096 positions and 12,288 indices. Indices become local U32 offsets. The fourth position component originally packs texture information and is set to one for projection. No pointer into a viewer buffer outlives extraction.

The [static arena](core/mesh_arena.h) checks both position and index bytes before sharing. Neither an equal hash nor a reused GL name proves equality. New data is appended. If it will not fit, a repack of the requested working set is allowed only after the final reader completes. A failed batch has no published offsets. This small pool supports three worst-case samples. A large production allocator will need eviction and incremental relocation. Per-frame skinned and proxy data remain outside the arena. The three-slot persistent upload ring only stages transfers. Its slots are fence protected.

The [device pass](gl46/geometry_check.h) binds one VAO and submits the compatible position-only ranges in one indexed indirect call to a private 256 × 144 target. `firstIndex` and `baseVertex` address different meshes. Each command has one instance. A nonzero `baseInstance` selects a 224-byte table row with three transforms, tint and display-local material, texture, draw and pass identifiers. [Slang](shaders/window_geometry.slang) consumes the transforms and tint. The [build check](proof/window_geometry.py) verifies the emitted GLSL 460 and its SPIR-V translations, including offsets, precision and position invariance. Direct Slang SPIR-V serves as a layout check only.

A delayed samples-passed query protects the command and table buffers. A busy pass skips that sample. The viewer reports sources, ranges, retained draws, within-batch sharing, new geometry bytes, compactions and covered samples. Geometry bytes exclude command and table updates. The visible material and shadow producers still own their draws. A production draw must preserve all attributes, texture indexing, culling, shader state, depth and ordering. One call for this flat pass says nothing about the number of compatible visible batches.

## Results and next decisions

* The [driver test](proof/window_geometry_test.cpp) on an RTX 5070 Ti with driver 621.47 checked every pixel of three overlapping draws at large coordinates, including a clipped control and a tint edit. Two unique streams required 176 bytes initially, zero on reuse and 88 for a single edited stream. One call also processed 64 distinct source records. Both mapping modes passed maximum-size transfers, fence-gated repack, malformed inputs, state restoration and close with work in flight. Synchronous inspection is confined to the test.
* The [recorded scene analysis](evidence/room-repeats.json) found 620 of 725 and 2,658 of 3,712 eligible rigid part occurrences in repeated geometry and recorded material groups across two series of twelve samples. [Replay](proof/room_repeats.py) counts occurrences within each sample. Slot order, missing bindings and off-camera candidates prevent inferring legal draw merges. Inactive LLFace vertices may already include object transforms, which limits sharing after packing. Keep true multi-instance draws for M6, after measuring complete state and object-local geometry.
* The [signed-out checks](evidence/m5-arena.json) cover cold and warm starts, Legacy bypass, resizing and shutdown. The embedded login page loaded on different sides of the comparison at different times. Outside its bounds and the caret, each pair differed at one pixel by one code value. No signed-out run exercised a world draw. Timing, visible parity and the live admission rate still require a signed-in run.

Use the [M5 runner sequence](30-viewer-device.md#repeat-the-local-checks) at this revision to reproduce the build and checks. The room analysis takes two private recording directories and emits only aggregates.
