<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Separate visible geometry and local shadow casters

Launch **`vulkanstorm-proxy.exe`** directly from the staged RelWithDebInfo directory. Keep its filename. The experiment selects the private lamp path in that executable on Windows with OpenGL 4.6, Stochastic shadows and projector detail enabled. Legacy still uses the original body and attachment draws. The [startup receipt](evidence/proxy-startup.json) covers two Stochastic launches, one with a warm shader cache, and a separate Legacy control. No login occurred.

## What changed after the 3.96 FPS walk

The [demand capture](19-shadow-demand.md) measured 93.02 ms in dynamic local shadow draws and 63.35 ms in fixed ones. The old simplified overlay required a suitable floor and could run after detailed work had already happened. The [new adapter](../../indra/newview/llprojectorshadows.cpp) bypasses detailed avatar scheduling before any dynamic face is queued. A moving wearer no longer forces the base of every intersected face to be redrawn before posing. Fixed pages still obey lamp, layout and scene invalidation, including the point and wide-projector repair rules.

The viewer still draws the original visible avatar. A single [posed shadow model](../../indra/newview/llproxygeometry.h) per wearer is built once per update and uploaded as a shared position and index stream. The ordinary render map, the classic body pools and the independent glTF traversal exclude worn and animated geometry in the fixed local pass. Guarded dynamic entry points reject the former detailed overlay. No previous pose or original mesh is substituted when a reduced part cannot be built. The sun and Legacy retain their existing caster rules.

* The local wearer gets a [reduced classic body](../../indra/newview/llproxyclassic.h) and [fitted attachments](../../indra/newview/llproxyfit.h). The cache stores reduced topology. Each frame samples the current morphs, skin transforms and rigid transforms. The attachment target is one sixteenth of each input face, with a second spatial reduction if the topology-aware result retains half or more. The attachment ceiling is 49,152 triangles. New reductions consume at most 24,576 source triangles per frame, allowing one larger face by itself.
* Others use a 3,720-triangle articulated body and at most 48 fitted shell patches of 24 triangles each. After 128 detailed proxies the ordinary fallback is a 24-triangle shell. A missing animesh never creates a human placeholder. Tiny, unready, over-budget or irreducible attachments can be omitted. A missing classic fit uses the articulated body. Texture cutouts, transparency, independent glTF attachments and flexible or non-mesh prim attachments need further work.
* The [lamp pass](../../indra/newview/llproxypass.h) projects posed bounds into the drawn lamp pose. It submits only intersecting wearers. It reuses one D32F eight-sample scratch face and six R32UI layers, with 512×512 interiors and 16 guard texels per edge. A padded scissor bounds the raster and resolve. Each light consumes its result immediately. Missing tiles, empty faces and frame changes disable stale lookups.
* [Slang](proof/proxy_caster.slang) resolves two axial depth groups with vote counts. The receiver compares depth and reconstructs a positive cubic filter with four texture gathers. This applies to the whole avatar, other wearers and the room, independent of floor height. The three private lamp programs retain the fixed utility's contact, tint, distance fade and depth terms. Generated code is embedded in the binary. All 255 protected shader assets and the older standalone composite fragment matched their existing hashes.

## What the tests establish

The [initial shell comparison](evidence/proxy-self.json) and [fitted comparison](evidence/proxy-fitted-self.json) cover six recorded poses and 562,968 visible front and back pixels. The reference and candidates use the same eight-sample receiver with complete visible creator geometry. The figures below are errors in visibility in percentage points over lamp-facing receiver and point-light pairs.

| View | Pairs | Shell mean absolute error | Fitted mean absolute error | Fitted p95 |
| --- | ---: | ---: | ---: | ---: |
| Front | 866,299 | 9.14 | 1.65 | 7.47 |
| Back | 1,066,711 | 9.51 | 1.44 | 6.85 |

The fitted wearer used 39,282–40,775 triangles. Rear errors over 50 points too bright fell from 26,992 to 15. Another 119 rear pairs were over 50 points too dark. The replay assumes opaque two-sided surfaces with nonzero base alpha and a warm cache. Packet order and first-reference vertex renumbering can differ from viewer selection. It omits baked alpha, light weights, contact, receiver offsets and other world occluders. These numbers measure geometry sensitivity. Final appearance and motion remain open.

The [native lamp loop](evidence/proxy-crowd.json) ran 40 times on the RTX 5070 Ti with one fitted wearer and 59 shell wearers placed synthetically under 20 recorded point lights and 26 projectors. It published 97 faces, 9.59 million triangles and 9.26 million resolved texels. CPU submission was 0.83 ms median and 0.98 ms p95. GPU elapsed was 2.31 ms median and 2.71 ms p95. These intervals overlap. Geometry was already posed and resident. The test excludes skinning, cache builds, uploads, static shadows, the receiving fragment work and the rest of the frame. The [separate geometry sweep](evidence/crowd-raster.json) uses another raster harness and should be compared only within that harness.

The [GL fixture](proof/proxy_pass_test.cpp) checks state restoration, offsets, clipping, near-plane crossings, high elevation, empty lights and stale frames. [Coverage](evidence/proxy-gpu.json) checks zero through eight votes and every gather component. [Integrated lighting](evidence/proxy-receiver.json) checks all cube faces and a narrow projector, including fixed occlusion, tint and contact. Inactive coverage matched the original utility bit for bit.

## Reproduce the build and checks

Use an Autobuild RelWithDebInfo viewer tree with its dependencies and runtime assets staged, MSVC, local on-demand Tracy CPU and GPU instrumentation, the Slang toolchain, glslang and SPIR-V tools. The private MSBuild targets reuse the virtual viewer's object directory. On a fresh machine build the dependencies first. The ordinary build command below includes project references. The startup verifier additionally checks earlier local control binaries and their symbols. No credentials, original recordings, private room packets, compiled viewers or local symbol files are stored in Git.

```powershell
$p = 'experiments/llrender/proof'
$env:TEMP = $env:TMP = (New-Item -ItemType Directory -Force .fixture-tmp/m01).FullName
python -B "$p/proxy_build.py"
python -B "$p/proxy_admission.py" --test
$props = (Resolve-Path "$p/proxy.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false "/p:ForceImportBeforeCppTargets=$props"
python -B "$p/proxy_receiver_test.py"
python -B "$p/proxy_gpu_test.py"
& "$p/proxy_fit_test.cmd"
python -B "$p/proxy_startup.py"
```

With the private room packets available, pass their directory to `proxy_fitted_self.py` and `proxy_crowd.py`. The latter builds the native GL test and runs the timed lamp loop. Use `proxy_startup.py --prelogin --record` to replace the local receipt after a new successful isolated startup series.

## Live gate

After loading the outfit and crowd, collect a normal walk with Tracy. Include the back, ground, point lights and projector cones. No prescribed route. Use `proxy_admission.py` with that session's viewer log to check actual own-avatar submissions, proxy work, zero old pose dispatches and zero detailed rigged draws. Inspect the Tracy zones `proxy pose and upload`, `proxy lamp` and `proxy depth and coverage` alongside fixed work and whole frames. A 40 ms frame is the moving floor. There is no in-world proxy measurement yet. Legacy remains the independent full-detail control.
