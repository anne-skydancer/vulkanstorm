// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>

namespace llmeasure
{
// The viewer tracks one texture target per unit, but the context stores
// one binding per target. Borrow just the four targets used by this pass.
class Inputs final
{
    std::array<GLuint, 4> mImages{}, mSamplers{};
    GLint mActive{};
    bool mEmpty{}, mOverride{};

public:
    explicit Inputs(const std::array<GLuint, 4>& names) noexcept
    {
        for (GLuint i = 0; i < 4; ++i)
        {
            GLint image{}, sampler{};
            glGetIntegeri_v(i == 3 ? GL_TEXTURE_BINDING_2D : GL_TEXTURE_BINDING_2D_MULTISAMPLE, i, &image);
            glGetIntegeri_v(GL_SAMPLER_BINDING, i, &sampler);
            mImages[i] = GLuint(image);
            mSamplers[i] = GLuint(sampler);
            mEmpty |= image == 0;
            mOverride |= sampler != 0;
        }
        if (mEmpty) glGetIntegerv(GL_ACTIVE_TEXTURE, &mActive);
        if (mOverride) glBindSamplers(0, 4, nullptr);
        glBindTextures(0, 4, names.data());
    }

    Inputs(const Inputs&) = delete;
    Inputs& operator=(const Inputs&) = delete;

    ~Inputs()
    {
        if (!mEmpty)
        {
            glBindTextures(0, 4, mImages.data());
        }
        else
        {
            // A zero in glBindTextures would clear every target on the unit.
            for (GLuint i = 0; i < 4; ++i)
            {
                if (mImages[i]) glBindTextureUnit(i, mImages[i]);
                else
                {
                    glActiveTexture(GL_TEXTURE0 + i);
                    glBindTexture(i == 3 ? GL_TEXTURE_2D : GL_TEXTURE_2D_MULTISAMPLE, 0);
                }
            }
            glActiveTexture(mActive);
        }
        if (mOverride) glBindSamplers(0, 4, mSamplers.data());
    }
};

inline void submit(GLuint program, GLuint array, const std::array<GLuint, 4>& names) noexcept
{
    GLint previousArray{}, previousProgram{};
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previousArray);
    glGetIntegerv(GL_CURRENT_PROGRAM, &previousProgram);
    Inputs inputs(names);
    glUseProgram(program);
    glBindVertexArray(array);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(previousArray);
    glUseProgram(previousProgram);
}
}
