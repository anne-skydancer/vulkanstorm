<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 53 · The texture used at the draw

[Design index](README.md) · [Earlier home run](52-wearer-fit.md) · [Cloud edges](54-cloud-edges.md) · [Transparent edges](55-transparent-edges.md)

Run **`build-vc180-m1/newview/M5Texture/RelWithDebInfo/vulkanstorm-m5-lod.exe`** directly. The previous M5Fit executable remains separate. Only main-view ordinary stochastic submissions enter this texture path. Legacy shadows, body selection, pose, floor transforms and the fixed local-light filter keep their prior code.

## Why the name could be missing

In M5Fit, [84 of 66,100 commands](evidence/m5-fit-world.json) requested an existing base texture with no published GL name. Counting requests alone cannot tell what was sampled. The [unit binder](../../indra/llrender/llrender.cpp) can request an immediate update and call [bindDefaultImage](../../indra/newview/llviewertexture.cpp) inside the same submission. The logical texture can still have name zero after a successful grey bind. Assigning white to every missing entry would change the material. Taking the current contents of an untouched unit would also mistake another face's texture for this one.

## Ownership and lifetime

- [The pool](../../indra/newview/lldrawpoolalpha.cpp) gives each eligible draw its own short-lived binding table. [The glTF caller](../../indra/newview/llfetchedgltfmaterial.cpp) retains its media overrides on **both** base and emission, its normal discard decision, its default maps, all UV transforms and all scalar uniforms. The normal choice is captured where made, avoiding a second read of mutable discard state. An early palette rejection discards the table.
- [The M5 adapter](../../indra/newview/render_extract/m5_alpha.cpp) selects the current program's actual units or the explicit indexed base unit. It executes each active material texture bind once using the existing GL 4.6 texture-unit backend. This preserves activity tracking, dirty options, upload requests, default image selection and unit-cache coherence. The ordinary shader, geometry and draw still belong to the viewer. Particles, residual custom blending, glow-only, sorted, depth restoration and auxiliary views retain the existing binder.
- The adapter reconciles the selected name and final cached 2D binding immediately after the draw. A missing published name may resolve to the displayed grey or null image. Other stale names, wrong targets, holes, colliding units and out-of-range indexed slots are ineligible. A shader can omit a sampler. Non-glare alpha-only phases may also omit material maps which the colour pass needs. An unused slot carries no implied image.
- [The ordered stream](core/alpha_stream.h) compares logical requests in their original order. Each texture has three independent unit observations. Changing a program's unit layout is legal. A change of sampled image or fallback route between passes blocks the row. Rigged rows retain separate runs. Blocked commands remain in the original order and are drawn. A consumer must check availability on every map before assuming those inputs are usable.
- A ready row establishes same-submission name agreement only. Worker metadata stays unverified. In-place media updates and name replacement preclude reuse by a later frame. There is no deferred texture lease, replacement sampler, change of upload context or additional wait. The retained values are run keys and diagnostics. Replaying a draw later would require content revisions, sampler ownership and retirement against GPU completion.

## Checks

[The fixture](proof/texture_handoff.py) compiles the actual binder methods with deliberately stale units. It checks fallbacks, media sharing, inactive uniforms, sparse lists, a changed target, aliased units, name replacement, logical identity and agreement across all three passes. It rejects incomplete or contradictory driver summaries. The M5 contracts also exercise borrowed GL texture and sampler state, including unrelated cube and multisample targets.

A test-only Windows environment flag, `VKSTORM_TEST_TEXTURES=1`, enables up to 32 ordinary samples and 32 fallback samples per pass. It compares the cache to the driver and checks for external sampler overrides. Ordinary samples are spread across displays. Transient fallback observations are sampled immediately. These counters cover attempted draws. A qualifying session requires zero rejected frames, zero driver mismatches, no sampled override and one clean shutdown. Normal launches make no additional GL state queries.

Run `python -B experiments/llrender/proof/m5_core.py --texture` with the actions `stage`, `contracts`, `build`, `probe`, `shadow-modes`, `smoke` and `record` in order. The stage verifies the resident runtime, copies it into an isolated folder and substitutes only the four shader files named in Chapters 54 and 55. The paired Slang measurement is compiled into the executable. Verify the signed-in aggregate with `python -B experiments/llrender/proof/texture_handoff.py --world <closed-log>`. The original log stays private.

## Integrated result

The [viewer receipt](evidence/m5-texture-viewer.json) pins RelWithDebInfo with CPU and GPU Tracy, SHA-256 `0cae6ea9941513df5ed26c3363e977f8a0c605051aaa5dc43d24cf0005d3210d`. All 24,571 staged files were checked. The original viewer and its shader tree retain their expected digests. Cold and warm starts, Legacy bypass, device admission, resize and shutdown passed. The first sandboxed contract run lacked a texture-unit result. The runner now rejects negative Windows process exits as well as positive failures. A native rerun completed all 256 borrowed texture and sampler masks, nine owned ranges and the remaining M5 contracts.

The Windows compositor capture provided no usable client image at 1280 × 800, 1024 × 768 or 1280 × 800 on return. A repeated candidate run and a separate run of the pinned M5Fit control had the same outcome. The actual extents matched in every case. The signed-out pixel comparison remains unproven.

The [signed-in home run](evidence/m5-texture-world.json) closed normally on 20 December 2026. All 18,408 recorded transparency frames agreed across three phases. All 179,405 commands had complete effective texture routes. Six requested base textures had no published name. Each used the grey fallback in all three phases. The driver matched all 18 of these samples and 96 ordinary samples with no external sampler override. Across the accepted frames there were 1,003,337 direct slot observations, 18 grey, 178,900 unused and none unresolved. This session did not exercise the null-image or flat-normal route. The number of missing requests depends on streaming. Comparing it to the earlier 84 cannot establish a change in loading time.

All 1,151 record sweeps were clean. All 31,350 transferred sun draws had matching exclusions, all 33,194,383 checked live vertex positions agreed and all 289 covered private depth comparisons matched across the four cascades. The [wearer summary](evidence/m5-texture-appearance-world.json) counted 18,368 wearer updates in complete blocks, 57,057 lamp faces with the wearer, no empty wearer casters and no missed publications. The settled fit retained 48,881 triangles with three unfitted faces. These checks cover measured ownership and geometry. They do not establish final frame appearance.

The [14-second local Tracy sample](evidence/m5-texture-profile.json) includes 2,464 CPU frames and 2,463 complete stochastic GPU sequences. The viewer reported a 2560 × 1350 target with eight samples. The mean CPU frame was 5.701 ms. The GPU stochastic outer scopes averaged 0.923 ms. The nested M5 measurement averaged 0.463 ms GPU and 0.159 ms CPU. The measurement is already included in the outer sum. The cost of the new binder was not isolated. This quiet home sample cannot predict a busy venue's performance.

The next draw transfer must preserve per-stage bindings and the actual material uniforms, animated texture matrices, rigs, rank and seed at the point of use. No run compiled from these observations alone may replay raw texture names on another display.
