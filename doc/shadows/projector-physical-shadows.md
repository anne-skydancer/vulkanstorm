<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Physical Projector Shadows: Transmittance Atlas & Cube-Face Wide Projection

## Problem
Under Stochastic shadows (`RenderShadowMethod 2`), outdoor sun/moon shadows (cascades 0–1) look crisp and physically consistent, including Beer-Lambert colored/attenuated shadows through sheer fabrics and stained glass. Indoor projector shadows diverged in two fundamental ways:

1. **Sheer & translucent casters**: Projectors were depth-only (`GL_DEPTH_COMPONENT32F`) with a hard binary alpha cutoff (`LLLocalShadowGL::kLocalAlphaCutoff`). Any sheer fabric or frosted lamp shade with `alpha >= cutoff` wrote 100% opaque depth (blocking light completely), while `alpha < cutoff` was 100% discarded (casting zero shadow). Single-sided `GL_CULL_FACE` and `depth_clamp = false` also dropped thin shades and close fixtures.
2. **Wide area-light projectors (`FOV > 93°`, up to `175°`)**: Planar `4×4` tangent-plane subdivision (`kMaxGrid = 4`) blows up as `tan(FOV/2) → ∞` (`tan(85°) = 11.4`, `tan(87.5°) = 22.9`) and requests 16 tiles per lamp — exhausting even an `8192×8192` atlas and forcing wide ceiling lights down to `256×256`/`512×512` (`3.6–15 cm` world texels) while collapsing `near_clip` to millimeters.

## Design

### 1. Paired Cached Transmittance Atlas (`RGBA16`)
- Allocate `mTransAtlasS` and `mTransAtlasL` (`GL_RGBA16`, `GL_LINEAR`, `GL_CLAMP_TO_EDGE`) paired with `mAtlasS` and `mAtlasL` on `mFboS` / `mFboL` (`GL_COLOR_ATTACHMENT0`), with graceful fallback to depth-only on low-VRAM allocation failure.
- In `LLProjectorShadows::renderTile()`:
  - Clear both depth (`1.0`) and transmittance (`vec4(1.0)` = full RGB transmission, min blocker depth `1.0`).
  - Call `gPipeline.renderShadow(..., /*depth_clamp=*/true, /*has_trans=*/true)`, reusing the exact sun cascade two-pass `renderAlphaObjects()` pipeline:
    - **Pass 1**: writes opaque depth (`alpha >= 0.98`) to D32F.
    - **Pass 2**: disables `GL_CULL_FACE` for thin/sheer casters and accumulates Beer-Lambert RGB transmittance (`exp(-alpha * absorb)`) + min blocker depth in A (`GL_FUNC_ADD, GL_MIN`) for `0.02 < alpha < 0.98`.
  - Copy both `mAtlasS → mAtlasL` and `mTransAtlasS → mTransAtlasL` (static rooms pay **zero per-frame render cost**).
- Bind `mTransAtlasL` to `proj_shadow_trans_atlas` (`LLShaderMgr::PROJ_SHADOW_TRANS_ATLAS`) and multiply projector lighting in `spotLightF.glsl` by the `vec3` transmittance × scalar opaque shadow visibility.

### 2. Cube-Face Projection (≤5 Faces) for Wide Projectors (`tan > 1.05`)
- Replace planar `4×4` (up to 16 cells) with **≤5 right-handed 90° cube faces** in the projector's local frame (`-Z` front, `+X/-X` if `tan_x > 1.05`, `+Y/-Y` if `tan_y > 1.05`), each widened by `kCellGuard = 16` texels (`t_guard = Nc / Ni`):
  - **3.2× fewer tiles** per wide lamp (≤5 vs 16), eliminating atlas exhaustion and `mLevel` collapse.
  - **Zero `tan(FOV/2)` blowup**: every face has `FOV = 90°` (`tan = 1.0`) and a clean `near_clip = max(0.05 m, g.dist + 0.01 m)`.
  - Encoded in the existing `proj_shadow_grid` uniform (`grid.x < 0.0`, `grid.y = near`, `grid.z = far`, `grid.w = guard`) and `proj_shadow_cells[0..4]` with zero new per-light uniforms.
  - `GL_DEPTH_CLAMP` enabled on projector renders and grazing bias clamped to `<= 0.03 m` so passing under objects never detaches shadows.
