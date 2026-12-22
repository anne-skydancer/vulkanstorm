// SPDX-License-Identifier: GPL-3.0-or-later
// Shared by the WGL and SDL tests. Verify both logical channel interpretation
// and the byte stream used by subimage upload, downscale and readback.
#pragma once
#include "../../indra/llrender/llimagetransfer.h"
#include <array>
#include <stdexcept>

inline void checkCoreImages()
{
    static_assert(llimage::requiresSingleUpload("D3D12 (NVIDIA GEFORCE RTX 5070 TI)", "4.6 (Core Profile) Mesa 26.2.4"));
    static_assert(llimage::requiresSingleUpload("D3D12 (AMD RADEON)", "4.6 (Core Profile) Mesa 26.2.4"));
    static_assert(!llimage::requiresSingleUpload("NVIDIA GEFORCE RTX 5070 TI", "4.6.0 NVIDIA 621.47"));
    static_assert(!llimage::requiresSingleUpload("D3D12 (NVIDIA)", "4.6.0 Test"));
    static_assert(!llimage::requiresSingleUpload("LLVMPIPE", "4.6 (Core Profile) Mesa 26.2.4"));
    static_assert(!llimage::requiresSingleUpload("AMD RADEON", "4.6 (Core Profile) Mesa 26.2.4"));
    static_assert(!llimage::requiresSingleUpload("", ""));
    const auto require = [](bool ok) {
        if (!ok) throw std::runtime_error("Core image transfer mismatch");
    };
    using Channels = std::array<GLint, 4>;
    const Channels identity{GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA};
    const auto swizzle = [](GLenum target) {
        Channels actual{};
        glGetTexParameteriv(target, GL_TEXTURE_SWIZZLE_RGBA, actual.data());
        return actual;
    };
    const auto ordinary = llimage::transfer(GL_RGBA, GL_RGBA8, true);
    require(!ordinary.channels && ordinary.pixels == GL_RGBA && ordinary.storage == GL_RGBA8);
    GLint texture{}, cube{};
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
    glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &cube);
    for (auto logical : {GL_ALPHA, GL_LUMINANCE, GL_LUMINANCE_ALPHA})
    {
        const auto format = llimage::transfer(logical, logical, true);
        const auto legacy = llimage::transfer(logical, logical, false);
        const bool pair = logical == GL_LUMINANCE_ALPHA;
        const Channels expected = logical == GL_ALPHA ? Channels{GL_ZERO, GL_ZERO, GL_ZERO, GL_RED} :
            Channels{GL_RED, GL_RED, GL_RED, pair ? GL_GREEN : GL_ONE};
        require(legacy.pixels == GLenum(logical) && legacy.storage == logical && !legacy.channels);
        require(format.pixels == GLenum(pair ? GL_RG : GL_RED) && format.storage == (pair ? GL_RG8 : GL_R8));
        GLuint names[2]{};
        glGenTextures(2, names);
        glBindTexture(GL_TEXTURE_2D, names[0]);
        glBindTexture(GL_TEXTURE_CUBE_MAP, names[1]);
        format.sampling(GL_TEXTURE_CUBE_MAP_NEGATIVE_Z);
        require(swizzle(GL_TEXTURE_CUBE_MAP) == expected && swizzle(GL_TEXTURE_2D) == identity);
        format.sampling(GL_TEXTURE_2D);
        require(swizzle(GL_TEXTURE_2D) == expected);
        glTexImage2D(GL_TEXTURE_2D, 0, format.storage, 4, 1, 0, format.pixels, GL_UNSIGNED_BYTE, nullptr);
        const std::array<unsigned char, 8> bytes{9, 43, 55, 169, 31, 12, 201, 88};
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 1, format.pixels, GL_UNSIGNED_BYTE, bytes.data());
        format.sampling(GL_TEXTURE_2D, true);
        require(swizzle(GL_TEXTURE_2D) == identity);
        format.sampling(GL_TEXTURE_2D);
        std::array<unsigned char, 8> result{};
        glGetTexImage(GL_TEXTURE_2D, 0, format.pixels, GL_UNSIGNED_BYTE, result.data());
        require(swizzle(GL_TEXTURE_2D) == expected);
        for (int i = 0; i < (pair ? 8 : 4); ++i) require(result[i] == bytes[i]);
        glDeleteTextures(2, names);
    }
    glBindTexture(GL_TEXTURE_2D, GLuint(texture));
    glBindTexture(GL_TEXTURE_CUBE_MAP, GLuint(cube));
    require(glGetError() == GL_NO_ERROR);
    std::cout << "PASS core R8/RG8, cube swizzle isolation, raw transfer and logical channel restore\n";
}
