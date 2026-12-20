// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class LLDrawInfo;
class LLRenderTarget;

namespace render_extract::m5
{
// Only the main deferred pass enters this scope. The surrounding viewer
// owns the textures and keeps the depth attachment alive through lighting.
enum class Surface { simple, mask, pbr, material, bump };
#if LL_WINDOWS
struct GBuffer
{
    explicit GBuffer(LLRenderTarget& target,bool main) noexcept;
    ~GBuffer();
    GBuffer(const GBuffer&)=delete;
    GBuffer& operator=(const GBuffer&)=delete;
private:
    bool entered{};
};
// A true return consumes this occurrence once. No reference survives the
// call. The owner never handles the avatar diagnostic's private redraw.
bool submitOpaque(const LLDrawInfo&,Surface) noexcept;
bool inGBuffer() noexcept;
#else
struct GBuffer { GBuffer(LLRenderTarget&,bool) {} };
inline bool submitOpaque(const LLDrawInfo&,Surface) noexcept { return false; }
inline bool inGBuffer() noexcept { return false; }
#endif
}
