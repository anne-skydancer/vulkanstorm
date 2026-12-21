// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"
#include "llalphameasure.h"
#include "llgeometrydevice.h"

#if LL_HAS_GL46_DEVICE
#include "llgl46entry.h"
#include "llalphameasureinputs.h"
#include "llslangmeasure.inl"

namespace llmeasure
{
namespace
{
bool attach(GLuint program, GLenum stage, const char* text)
{
    const GLuint shader = glCreateShader(stage);
    if (!shader) return false;
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint compiled{};
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled) glAttachShader(program, shader);
    else
    {
        char reason[1024]{};
        glGetShaderInfoLog(shader, sizeof(reason), nullptr, reason);
        LL_WARNS("Shader") << "Slang alpha measurement compile failed " << reason << LL_ENDL;
    }
    glDeleteShader(shader);
    return compiled != 0;
}

bool link(GLuint program)
{
    if (!attach(program, GL_VERTEX_SHADER, triangle) ||
        !attach(program, GL_FRAGMENT_SHADER, current)) return false;
    glLinkProgram(program);
    GLint linked{};
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked)
    {
        char reason[1024]{};
        glGetProgramInfoLog(program, sizeof(reason), nullptr, reason);
        LL_WARNS("Shader") << "Slang alpha measurement link failed " << reason << LL_ENDL;
        return false;
    }

    // Validate the actual driver interface in addition to the build-time
    // reflection. An aliased sampler or missing output must fail before use.
    GLint count{};
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &count);
    if (count != 4) return false;
    unsigned seen{};
    for (GLuint i = 0; i < 4; ++i)
    {
        GLchar key[128]{};
        GLenum type{};
        GLint size{}, unit{};
        glGetActiveUniform(program, i, sizeof(key), nullptr, &size, &type, key);
        const GLint location = glGetUniformLocation(program, key);
        if (location < 0 || size != 1) return false;
        glGetUniformiv(program, location, &unit);
        if (unit < 0 || unit > 3 ||
            type != GLenum(unit == 3 ? GL_SAMPLER_2D : GL_SAMPLER_2D_MULTISAMPLE)) return false;
        seen |= 1u << unit;
    }
    return seen == 15 &&
        glGetFragDataLocation(program, "entryPointParam_current_colour_0") == 0 &&
        glGetFragDataLocation(program, "entryPointParam_current_auxiliary_0") == 1 &&
        glGetFragDataLocation(program, "entryPointParam_current_mask_0") == 2;
}
}

void Pass::prepare()
{
    if (mAttempted || !llgeometry::available()) return;
    mAttempted = true;
    if (LL_GL46_ENTRY(glBindTextures) && LL_GL46_ENTRY(glBindSamplers) &&
        LL_GL46_ENTRY(glBindTextureUnit) && LL_GL46_ENTRY(glGetIntegeri_v) &&
        LL_GL46_ENTRY(glGetFragDataLocation) && LL_GL46_ENTRY(glGetUniformiv))
    {
        const GLuint program = glCreateProgram();
        if (program && link(program))
        {
            glCreateVertexArrays(1, &mArray);
            if (mArray)
            {
                mProgram = program;
                LL_INFOS("Pipeline") << "Slang alpha measurement ready" << LL_ENDL;
                return;
            }
        }
        if (program) glDeleteProgram(program);
    }
    LL_WARNS("Pipeline") << "Slang alpha measurement unavailable, keeping the viewer program" << LL_ENDL;
}

bool Pass::draw(const std::array<std::uint32_t, 4>& inputs) const noexcept
{
    if (!mProgram || !llgeometry::active() || !llgeometry::available()) return false;
    for (const auto name : inputs) if (!name) return false;
    submit(mProgram, mArray, inputs);
    return true;
}

void Pass::release() noexcept
{
    // Only the owning display context may delete these names. GL retains
    // pending draws, so teardown needs no readback or synchronous wait.
    if (mProgram && llgeometry::available() && glGetGraphicsResetStatus() == GL_NO_ERROR)
    {
        glDeleteVertexArrays(1, &mArray);
        glDeleteProgram(mProgram);
    }
    mArray = mProgram = 0;
    mAttempted = false;
}
}
#else
void llmeasure::Pass::prepare() {}
bool llmeasure::Pass::draw(const std::array<std::uint32_t, 4>&) const noexcept { return false; }
void llmeasure::Pass::release() noexcept {}
#endif
