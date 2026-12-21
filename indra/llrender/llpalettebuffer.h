// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llpaletteshader.h"

namespace llgeometry::gl46
{
// The display owner is the only writer to indexed SSBO slot 7. Borrow
// it on the first successful upload. Re-querying at each spatial group
// can serialize the driver. Multi-bind leaves the generic binding alone.
class PaletteBuffer final
{
    static constexpr GLuint slot = pose::binding;
    GLuint mPrior{}, mBuffer{};
    GLint64 mStart{}, mSize{};

public:
    void bind(GLuint buffer) noexcept
    {
        if (!buffer || buffer == mBuffer) return;
        if (!mBuffer)
        {
            GLint previous{};
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, slot, &previous);
            mPrior = GLuint(previous);
            if (mPrior)
            {
                glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, slot, &mStart);
                glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, slot, &mSize);
            }
        }
        mBuffer = buffer;
        glBindBuffersBase(GL_SHADER_STORAGE_BUFFER, slot, 1, &mBuffer);
    }

    // Called explicitly on the owning context. A lost context is abandoned.
    void restore() noexcept
    {
        if (!mBuffer) return;
        if (mPrior && mSize > 0)
        {
            const GLintptr start = GLintptr(mStart);
            const GLsizeiptr size = GLsizeiptr(mSize);
            glBindBuffersRange(GL_SHADER_STORAGE_BUFFER, slot, 1, &mPrior, &start, &size);
        }
        else glBindBuffersBase(GL_SHADER_STORAGE_BUFFER, slot, 1, &mPrior);
        mBuffer = 0;
    }
};
}
