// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string_view>

namespace llimage
{
// Mesa D3D12 can block in glTexSubImage2D when a redefined texture is
// filled in strips. Match the translation driver, independent of the GPU.
inline constexpr bool requiresSingleUpload(std::string_view renderer, std::string_view version) noexcept
{
    return renderer.substr(0, 7) == "D3D12 (" && version.find("Mesa ") != std::string_view::npos;
}

// The viewer retains its logical format for decoders and CPU-side alpha.
// Core-profile transfer and readback use the physical channels instead.
struct Transfer
{
    GLenum pixels;
    GLint storage;
    const GLint* channels;

    void sampling(GLenum target, bool raw = false) const noexcept
    {
        if (!channels) return;
        if (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && target <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z)
            target = GL_TEXTURE_CUBE_MAP;
        static constexpr GLint identity[] = {GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA};
        glTexParameteriv(target, GL_TEXTURE_SWIZZLE_RGBA, raw ? identity : channels);
    }
};

inline Transfer transfer(GLenum pixels, GLint storage, bool swizzle) noexcept
{
    if (swizzle)
    {
        static constexpr GLint alpha[] = {GL_ZERO, GL_ZERO, GL_ZERO, GL_RED};
        static constexpr GLint luminance[] = {GL_RED, GL_RED, GL_RED, GL_ONE};
        static constexpr GLint both[] = {GL_RED, GL_RED, GL_RED, GL_GREEN};
        if (pixels == GL_ALPHA) return {GL_RED, GL_R8, alpha};
        if (pixels == GL_LUMINANCE) return {GL_RED, GL_R8, luminance};
        if (pixels == GL_LUMINANCE_ALPHA) return {GL_RG, GL_RG8, both};
    }
    return {pixels, storage, nullptr};
}
}
