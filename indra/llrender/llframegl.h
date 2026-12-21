// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llgl46entry.h"

// Requires the display's OpenGL entry points. Allocation is infrequent
// (surface creation / resize). No state queries or rebinding at draw time.
namespace llframe::gl46
{
inline bool supported() noexcept
{
    return LL_GL46_ENTRY(glCreateTextures) && LL_GL46_ENTRY(glTextureStorage2D) &&
        LL_GL46_ENTRY(glTextureParameteri) && LL_GL46_ENTRY(glCreateFramebuffers) &&
        LL_GL46_ENTRY(glNamedFramebufferTexture) && LL_GL46_ENTRY(glNamedFramebufferDrawBuffers) &&
        LL_GL46_ENTRY(glCheckNamedFramebufferStatus) && LL_GL46_ENTRY(glDeleteFramebuffers);
}

// A transaction on the display context. Only publish a complete pair. Until
// then no texture cache, allocation ledger or draw can observe these names.
class Pending final
{
public:
    Pending() = default;
    Pending(const Pending&) = delete;
    Pending& operator=(const Pending&) = delete;
    ~Pending()
    {
        if (fb[0] || fb[1]) glDeleteFramebuffers(2, fb);
        if (count) glDeleteTextures(count + 2, textures);
    }

    GLuint geometry() const { return fb[0]; }
    GLuint lighting() const { return fb[1]; }
    GLuint depth() const { return textures[0]; }
    GLuint litColor() const { return textures[1]; }
    const GLuint* colors() const { return textures + 2; }

    bool create(GLsizei width, GLsizei height, const GLenum* formats, GLsizei n)
    {
        if (count || !formats || width <= 0 || height <= 0 || (n != 3 && n != 4))
            return false;
        count = n;
        glCreateTextures(GL_TEXTURE_2D, n + 2, textures);
        glCreateFramebuffers(2, fb);
        if (glGetError() != GL_NO_ERROR || !geometry() || !lighting()) return false;

        for (GLsizei i = 0; i < n + 2; ++i)
        {
            const auto tex = textures[i];
            if (!tex) return false;
            const GLenum format = i == 0 ? GL_DEPTH_COMPONENT24 : i == 1 ? GL_RGBA16F : formats[i - 2];
            glTextureStorage2D(tex, 1, format, width, height);
            if (glGetError() != GL_NO_ERROR) return false;
            const GLint filter = i == 1 || i == 2 ? GL_LINEAR : GL_NEAREST;
            glTextureParameteri(tex, GL_TEXTURE_MIN_FILTER, filter);
            glTextureParameteri(tex, GL_TEXTURE_MAG_FILTER, filter);
            if (i > 0)
            {
                glTextureParameteri(tex, GL_TEXTURE_WRAP_S, GL_MIRRORED_REPEAT);
                glTextureParameteri(tex, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT);
            }
        }

        constexpr GLenum slots[] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1,
                                     GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3 };
        for (GLsizei i = 0; i < n; ++i)
            glNamedFramebufferTexture(geometry(), slots[i], colors()[i], 0);
        glNamedFramebufferTexture(lighting(), slots[0], litColor(), 0);
        glNamedFramebufferDrawBuffers(geometry(), n, slots);
        glNamedFramebufferDrawBuffers(lighting(), 1, slots);
        for (auto fbo : fb)
        {
            glNamedFramebufferTexture(fbo, GL_DEPTH_ATTACHMENT, depth(), 0);
            const GLenum status = glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER);
            if (glGetError() != GL_NO_ERROR || status != GL_FRAMEBUFFER_COMPLETE)
                return false;
        }
        return true;
    }

    void published() noexcept
    {
        fb[0] = fb[1] = 0;
        count = 0;
    }

private:
    GLuint fb[2]{}, textures[6]{};
    GLsizei count{};
};
}
