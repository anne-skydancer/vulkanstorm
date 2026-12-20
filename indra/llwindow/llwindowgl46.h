// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#if LL_WINDOWS
#include "llwin32headers.h"
#include <GL/gl.h>
#include "GL/glext.h"
#endif

namespace llwindow
{
// LLWindowManager::createWindow flags. Only the experimental display opts in.
inline constexpr std::uint32_t requireGL46Core = 1u << 0;

#if LL_WINDOWS
// Valid on the final drawable, before binding any offscreen framebuffer.
// The bootstrap and the shared upload context have no presentation contract.
struct WindowProfile
{
    GLint major{}, minor{}, mask{}, doubleBuffered{}, sampleBuffers{-1};

    bool admitsGL46() const noexcept
    {
        return (major > 4 || (major == 4 && minor >= 6)) &&
               mask == GL_CONTEXT_CORE_PROFILE_BIT && doubleBuffered == GL_TRUE && sampleBuffers == 0;
    }

    static WindowProfile inspect(HGLRC context, HDC dc) noexcept
    {
        WindowProfile profile;
        if (!context || !dc || wglGetCurrentContext() != context ||
            wglGetCurrentDC() != dc || !WindowFromDC(dc))
            return profile;

        glGetIntegerv(GL_MAJOR_VERSION, &profile.major);
        glGetIntegerv(GL_MINOR_VERSION, &profile.minor);
        if (profile.major < 4) return profile;

        GLint framebuffer = -1;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
        if (framebuffer != 0) return profile;
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile.mask);
        glGetIntegerv(GL_DOUBLEBUFFER, &profile.doubleBuffered);
        glGetIntegerv(GL_SAMPLE_BUFFERS, &profile.sampleBuffers);
        return profile;
    }
};
#endif
}
