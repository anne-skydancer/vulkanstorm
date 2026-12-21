// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llgeometrydevice.h"

namespace llsurface
{
// Storage belongs to the outer display. Reset only the program selector
// at run boundaries so glow and auxiliary views use uniform skinning.
class PaletteBinding final
{
    GLuint mProgram{};
    GLint mLocation{}, mSelector{};

public:
    PaletteBinding() = default;
    PaletteBinding(const PaletteBinding&) = delete;
    PaletteBinding& operator=(const PaletteBinding&) = delete;
    ~PaletteBinding() { reset(); }

    void reset() noexcept
    {
        if (mProgram) glProgramUniform1i(mProgram, mLocation, 0);
        mProgram = 0;
        mSelector = 0;
    }

    void bind(GLuint program, GLint location, llgeometry::Palette pose) noexcept
    {
        if (mProgram != program)
        {
            reset();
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
