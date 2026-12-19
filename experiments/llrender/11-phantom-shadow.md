<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Phantom shadows under local lights

**19 December 2026 · codex/llrender-redesign**

A stationary downward projector and a single plane can produce a dark disc that changes diameter when only the camera moves. Correcting both position transforms removes it in the [GPU experiment](evidence/projector-orbit.json). The carpet doorway still needs an in-world check. The recordings contain no per-pixel lamp identity or depth samples. The retained room meshes do not establish which lamp and material were at that doorway.

The private clip has a dark span of 227, 513 and 214 screen pixels across a strip of carpet at 18.533, 18.567 and 18.667 seconds. A nearby door trim changes by one pixel at the first jump. These are screen chords. The dimensions below belong to a separate synthetic test.

## Why this can draw a circle

A static surface writes its depth into the lamp map. The lighting pass then predicts the depth of the same surface from the camera view. At high elevation, a precomputed single-precision projection times view matrix can give different answers in those passes. The old lookup also inverted the camera matrix in single precision and combined large translations after projection. This lets a small rotation change which side of the stored depth the floor lands on.

The normal offset in the existing filter is smallest directly below the lamp. It grows with the sine of the incidence angle. For a level floor and a lamp above it, points at a given radius have the same angle. When the depth discrepancy exceeds the protection near the centre, the floor shadows itself inside a circle. Changes in that discrepancy move the boundary. This requires neither a disc-shaped mesh nor a separate sheet. A real second surface can still produce its own shadow.

The [earlier point-light test](evidence/point-orbit.json) passed a precomputed ideal floor depth to the lookup. The new test rasterizes the floor with the actual vertex programs. It also reproduces false coverage in three point-light controls. The largest demonstrated pulsation is from the projector fixture. Neither result identifies the lamp in the clip.

## Two changes that must travel together

* [The shared transform](../../indra/newview/llshadowview.h) uses the actual affine render view and the lamp pose stored with the tile. It cancels the translation in double precision before projecting. The same transform supplies the eye-space lamp origin and the lookup matrix. This works with reflected views and applies to narrow projectors, wide projectors and point lights.
* [The static caster vertex](proof/local_shadow.slang) transforms each vertex into lamp space before projection. [The generator](proof/local_shadow.py) adapts Slang's matrix layout to the viewer's column-major uniforms and validates the two precise products. The viewer supplies its existing GLSL 430 preamble on GL 4.6. A separate [generated asset](../../indra/newview/app_settings/shaders/class1/deferred/localShadow.vert) serves opaque, tree, mask and PBR layouts. The original fragment programs still decide coverage and tint. The two translucent passes use the same positions and retain their existing depth tests.

[Shader selection](../../indra/newview/llviewershadermgr.cpp) confines the new vertex programs to unrigged static local shadow draws. Solar, rigged, dynamic and world vertex programs remain intact. The corrected lookup is shared by all surfaces receiving local light, including avatars. There is no change to avatar scheduling, geometry, filter constants, bias, map size or update frequency. The pre-4.6 path retains the original transform pair. No new compute dispatch or frame readback is involved.

## Controlled comparison

The [replay](proof/projector_orbit.py) draws two triangles with D32F depth, then samples the viewer's shadow utility using direct eye-space receivers. Each run has 180 camera angles, 1,024 samples per angle and a 2 mm pitch. A failing case contains at least one sample with visibility below 0.5 on the bare floor.

| Cases | Original | Lookup only | Caster only | Both |
| --- | ---: | ---: | ---: | ---: |
| 90 projector setups at 3,576 m | 33 | 11 | 28 | 0 |
| 9 projector height controls | 2 | 3 | 2 | 0 |
| 10 point-light controls | 3 | 3 | 0 | 0 |
| **109 setups** | **38** | **17** | **30** | **0** |

* The bare floor went from 5,024,147 falsely dark samples to zero in 20,090,880 comparisons. Adding a solid panel 10 cm above the left half gave the expected shadow on every sampled point, including those adjacent to its edge.
* With a 4 m overhead projector, 5 cm near clip, 12 m far clip, tangent of half the vertical field of view of 0.5 and 1,024 texels, the original dark span varied from 1.056 to 1.926 m. It changed by 0.650 m in one 2° step. The original three 512-square views at 150°, 152° and 154° had 169,266, 70,843 and 129,981 dark pixels. The corrected views had zero. The raised panel covered exactly 131,072 pixels in each view.
* With a 2.5 cm near clip and 2,048 texels, lookup alone introduced a 1.520 to 1.566 m false shadow in an originally clear case. This is why the depth change also covers masked geometry.
* [Vertex checks](proof/local_attributes.py) compare four layouts at low and high elevation. At low elevation the original outputs matched bit for bit. All four corrected layouts agreed on clip positions and D32F depths at both heights. The texture and index helpers are stubs in this check. [Transform checks](proof/shadow_view_test.cpp) include six axes, edges, corners, reflected views, rebasing and rounded translations. With synthetic lamps in 9,588 recorded camera views from three sessions, the worst local coordinate error across those runs went from 4.14769 to 0.001669 mm.

The GPU result is from the RTX 5070 Ti, NVIDIA 621.47. The fixture isolates depth. It omits material response, G-buffer reconstruction, screen-space occlusion, tint and live scheduling. It does not measure viewer frame time. Coloured or point-light shadows beyond the Firestorm 7.2.5 reference require their own physical controls.

## Reproduction

From the repository root, use the configured GL 4.6 development tree. The first command checks the generated vertex against the Slang source. Regeneration after a deliberate source edit uses `--write`. Keep the old 254 GLSL files and the receiver executable at their original hashes. The [startup check](proof/phantom_check.py) also verifies the extra vertex against the GPU evidence.

```powershell
$p = 'experiments/llrender/proof'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
python -B "$p/local_shadow.py"
python -B "$p/projector_orbit.py" --verify --image "$env:TEMP/phantom-orbit.png"
python -B "$p/local_attributes.py"
python -B "$p/point_orbit.py" --verify
python -B "$p/local_origin.py" --verify
python -B "$p/quality_policy_test.py"
g++ -std=c++20 -Wall -Wextra -Werror -O2 -Ibuild-vc180-m1/packages/include -Iindra/newview "$p/shadow_view_test.cpp" -o "$env:TEMP/phantom_view_test.exe"
& "$env:TEMP/phantom_view_test.exe"
foreach ($folder in '20261218-180721-room','20261218-183044-room','20261218-190745-complete') {
    & "$env:TEMP/phantom_view_test.exe" "reports/llrender/observations/$folder/packets/angles.bin"
}
$props = (Resolve-Path "$p/phantom.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$p/phantom_check.py" --prelogin
python -B "$p/phantom_check.py"
```

The [startup receipt](evidence/phantom-startup.json) covers a direct launch and cold and warm cache runs with blank profiles. These stop at the login screen. For an attended check open `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-phantom.exe` directly. After the room loads, move the camera around the carpet doorway. Check whether the disc still pulses and whether nearby real shadows remain. No timed walk, script or avatar test is required.
