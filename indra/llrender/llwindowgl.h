// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llframegl.h"
#include "llwindowframebuffer.h"

namespace llgeometry::gl46
{
// One private color/depth pair for the window. Keep the platform framebuffer
// available for compatibility rendering if an entry or a resource is missing.
// The display thread owns all names. No GL calls from destructors or workers.
class WindowSurface final
{
    struct Pair
    {
        GLuint fbo{}, images[2]{};
        GLuint width{}, height{};

        void release() noexcept
        {
            if (fbo) glDeleteFramebuffers(1, &fbo);
            if (images[0] || images[1]) glDeleteTextures(2, images);
            *this = {};
        }

        bool create(GLuint w, GLuint h) noexcept
        {
            glCreateFramebuffers(1, &fbo);
            glCreateTextures(GL_TEXTURE_2D, 2, images);
            if (glGetError() != GL_NO_ERROR || !fbo || !images[0] || !images[1]) return false;
            glTextureStorage2D(images[0], 1, GL_RGBA8, w, h);
            glTextureStorage2D(images[1], 1, GL_DEPTH_COMPONENT32F, w, h);
            if (glGetError() != GL_NO_ERROR) return false;
            glNamedFramebufferTexture(fbo, GL_COLOR_ATTACHMENT0, images[0], 0);
            glNamedFramebufferTexture(fbo, GL_DEPTH_ATTACHMENT, images[1], 0);
            const GLenum status = glCheckNamedFramebufferStatus(fbo, GL_FRAMEBUFFER);
            if (glGetError() != GL_NO_ERROR || status != GL_FRAMEBUFFER_COMPLETE) return false;
            width = w;
            height = h;
            return true;
        }
    };

    Pair mPair;
    GLsync mResize{};
    GLuint mLimit{};

    bool resize(GLuint w, GLuint h) noexcept
    {
        // No resize waits, including during an interactive window drag.
        // A busy retirement fence sends this frame to the native back buffer.
        if (mResize)
        {
            const auto result = glClientWaitSync(mResize, 0, 0);
            if (result == GL_TIMEOUT_EXPIRED) return false;
            glDeleteSync(mResize);
            mResize = nullptr;
            if (result != GL_CONDITION_SATISFIED && result != GL_ALREADY_SIGNALED)
            {
                mLimit = 0;
                return false;
            }
        }
        Pair next;
        if (!next.create(w, h) || (mPair.fbo && !(mResize = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0))))
        {
            next.release();
            mLimit = 0;
            return false;
        }
        mPair.release();
        mPair = next;
        return true;
    }

public:
    void open() noexcept
    {
        if (!llframe::gl46::supported() || !LL_GL46_ENTRY(glBindFramebuffer) ||
            !LL_GL46_ENTRY(glBlitNamedFramebuffer) || !LL_GL46_ENTRY(glEnablei) ||
            !LL_GL46_ENTRY(glDisablei)) return;
        GLint limit{};
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
        if (limit > 0) mLimit = GLuint(limit);
    }

    // At most two generations (8 bytes/pixel each), including old storage
    // still referenced by the GPU. Larger windows can render directly.
    GLuint acquire(GLuint w, GLuint h) noexcept
    {
        if (!w || !h || w > mLimit || h > mLimit || std::uint64_t(w) * h > (256ull << 20) / 8)
            return 0;
        if ((w != mPair.width || h != mPair.height) && !resize(w, h)) return 0;
        return mPair.fbo;
    }

    bool present(GLuint target) const noexcept
    {
        if (!target || target != mPair.fbo) return false;
        GLint draw{}, read{};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
        if (GLuint(draw) != target || GLuint(read) != target) return false;

        // The image already has its display transfer. Ignore a leftover UI
        // scissor for the copy, without changing any other indexed viewport.
        const bool clip = glIsEnabled(GL_SCISSOR_TEST) != 0;
        const bool encode = glIsEnabled(GL_FRAMEBUFFER_SRGB) != 0;
        if (clip) glDisablei(GL_SCISSOR_TEST, 0);
        if (encode) glDisable(GL_FRAMEBUFFER_SRGB);
        glBlitNamedFramebuffer(target, 0, 0, 0, mPair.width, mPair.height,
                               0, 0, mPair.width, mPair.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        if (encode) glEnable(GL_FRAMEBUFFER_SRGB);
        if (clip) glEnablei(GL_SCISSOR_TEST, 0);
        return true;
    }

    void close() noexcept
    {
        if (mResize) glDeleteSync(mResize);
        mResize = nullptr;
        mPair.release();
        mLimit = 0;
    }
};
}
