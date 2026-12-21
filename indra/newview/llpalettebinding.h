// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llgeometrydevice.h"
#include "llpaletteshader.h"

namespace llsurface
{
// Borrow one indexed binding for consecutive rigged draws. Multi-bind
// leaves the generic SSBO binding alone. All other users of a shared
// program (glow, auxiliary views, scene objects) expect uniform skinning.
class PaletteBinding final
{
    static constexpr GLuint slot = llgeometry::pose::binding;
    GLuint mPrior{}, mBuffer{}, mProgram{};
    GLint64 mStart{}, mSize{};
    GLint mLocation{}, mSelector{};

    void clearProgram() noexcept
    {
        if (mProgram) glProgramUniform1i(mProgram, mLocation, 0);
        mProgram = 0;
        mSelector = 0;
    }

public:
    PaletteBinding() = default;
    PaletteBinding(const PaletteBinding&) = delete;
    PaletteBinding& operator=(const PaletteBinding&) = delete;
    ~PaletteBinding() { reset(); }

    void reset() noexcept
    {
        if (!mBuffer) return;
        clearProgram();
        if (mPrior && mSize > 0)
        {
            const GLintptr start = GLintptr(mStart);
            const GLsizeiptr size = GLsizeiptr(mSize);
            glBindBuffersRange(GL_SHADER_STORAGE_BUFFER, slot, 1, &mPrior, &start, &size);
        }
        else glBindBuffersBase(GL_SHADER_STORAGE_BUFFER, slot, 1, &mPrior);
        mBuffer = 0;
    }

    void bind(GLuint program, GLint location, llgeometry::Palette pose) noexcept
    {
        if (mBuffer != pose.buffer)
        {
            reset();
            GLint previous{};
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, slot, &previous);
            mPrior = GLuint(previous);
            if (mPrior)
            {
                glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, slot, &mStart);
                glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, slot, &mSize);
            }
            mBuffer = pose.buffer;
            glBindBuffersBase(GL_SHADER_STORAGE_BUFFER, slot, 1, &mBuffer);
        }
        if (mProgram != program)
        {
            clearProgram();
            mProgram = program;
            mLocation = location;
        }
        if (mSelector != GLint(pose.selector))
        {
            // Do not pass an integer selector through the float cache.
            mSelector = GLint(pose.selector);
            glProgramUniform1i(program, location, mSelector);
        }
    }
};
}
