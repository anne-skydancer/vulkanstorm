# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual Slang measurement submission with a CPU model of GL binding state."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
TEMP = ROOT / '.fixture-tmp'
FIXTURE = r'''
#include <array>
#include <cassert>
#include <cstdint>
#include <type_traits>

using GLuint = std::uint32_t;
using GLenum = std::uint32_t;
using GLint = std::int32_t;
using GLsizei = std::int32_t;
constexpr GLenum GL_TEXTURE_2D = 0, GL_TEXTURE_2D_MULTISAMPLE = 1, GL_TEXTURE_CUBE_MAP = 2,
    GL_TEXTURE_BINDING_2D = 3, GL_TEXTURE_BINDING_2D_MULTISAMPLE = 4,
    GL_SAMPLER_BINDING = 5, GL_VERTEX_ARRAY_BINDING = 6, GL_CURRENT_PROGRAM = 7,
    GL_ACTIVE_TEXTURE = 8, GL_TRIANGLES = 9, GL_TEXTURE0 = 0x84c0;

struct State
{
    std::array<std::array<GLuint, 3>, 8> images{};
    std::array<GLuint, 8> samplers{};
    GLuint active{}, vao{}, program{};

    void expect(const State& expected) const
    {
        assert(images == expected.images && samplers == expected.samplers);
        assert(active == expected.active && vao == expected.vao && program == expected.program);
    }
};

State actual, during;
GLuint draws{};
constexpr GLuint program = 94, vao = 83;

void glGetIntegeri_v(GLenum pname, GLuint unit, GLint* value)
{
    assert(unit < actual.images.size());
    switch (pname)
    {
        case GL_TEXTURE_BINDING_2D: *value = actual.images[unit][GL_TEXTURE_2D]; break;
        case GL_TEXTURE_BINDING_2D_MULTISAMPLE: *value = actual.images[unit][GL_TEXTURE_2D_MULTISAMPLE]; break;
        case GL_SAMPLER_BINDING: *value = actual.samplers[unit]; break;
        default: assert(false);
    }
}
void glGetIntegerv(GLenum pname, GLint* value)
{
    switch (pname)
    {
        case GL_ACTIVE_TEXTURE: *value = actual.active; break;
        case GL_VERTEX_ARRAY_BINDING: *value = actual.vao; break;
        case GL_CURRENT_PROGRAM: *value = actual.program; break;
        default: assert(false);
    }
}
void glBindSamplers(GLuint first, GLsizei count, const GLuint* names)
{
    for (GLsizei i = 0; i < count; ++i)
        actual.samplers.at(first + i) = names ? names[i] : 0;
}
void glActiveTexture(GLenum unit)
{
    assert(unit >= GL_TEXTURE0 && unit < GL_TEXTURE0 + actual.images.size());
    actual.active = unit;
}
void glBindTexture(GLenum target, GLuint name)
{
    actual.images.at(actual.active - GL_TEXTURE0).at(target) = name;
}
void glBindTextureUnit(GLuint unit, GLuint name)
{
    // Encode the target in the last decimal digit. In real GL a nonzero
    // name binds only its own target, but zero clears *every* target.
    auto& targets = actual.images.at(unit);
    if (name) targets.at(name % 10) = name;
    else targets.fill(0);
}
void glBindTextures(GLuint first, GLsizei count, const GLuint* names)
{
    for (GLsizei i = 0; i < count; ++i)
        glBindTextureUnit(first + i, names ? names[i] : 0);
}
void glUseProgram(GLuint name) { actual.program = name; }
void glBindVertexArray(GLuint name) { actual.vao = name; }
void glDrawArrays(GLenum mode, GLint first, GLsizei count)
{
    assert(mode == GL_TRIANGLES && first == 0 && count == 3);
    ++draws;
    actual.expect(during);
}

#include "llalphameasureinputs.h"

int main()
{
    static_assert(!std::is_copy_constructible_v<llmeasure::Inputs>);
    static_assert(!std::is_copy_assignable_v<llmeasure::Inputs>);
    constexpr std::array<GLuint, 4> names{1001, 1011, 1021, 1030};
    for (unsigned images = 0; images != 16; ++images)
    for (unsigned samplers = 0; samplers != 16; ++samplers)
    for (GLuint active : {0u, 3u, 7u})
    for (unsigned caller = 0; caller != 4; ++caller)
    {
        State before{};
        before.active = GL_TEXTURE0 + active;
        before.program = caller & 1 ? 75 : 0;
        before.vao = caller & 2 ? 76 : 0;
        for (GLuint i = 0; i != before.images.size(); ++i)
        {
            const GLuint base = (i + 1) * 10;
            before.images[i] = {base, base + 1, base + GL_TEXTURE_CUBE_MAP};
            before.samplers[i] = 400 + i;
        }
        for (GLuint i = 0; i != 4; ++i)
        {
            auto& target = before.images[i][i == 3 ? GL_TEXTURE_2D : GL_TEXTURE_2D_MULTISAMPLE];
            if (!(images & (1u << i))) target = 0;
            if (!(samplers & (1u << i))) before.samplers[i] = 0;
        }
        actual = during = before;
        during.vao = vao;
        during.program = program;
        for (GLuint i = 0; i != 4; ++i)
        {
            during.images[i][i == 3 ? GL_TEXTURE_2D : GL_TEXTURE_2D_MULTISAMPLE] = names[i];
            during.samplers[i] = 0;
        }
        draws = 0;
        llmeasure::submit(program, vao, names);
        assert(draws == 1);
        actual.expect(before);
    }
}
'''


class MeasurementBindingsTest(unittest.TestCase):
    def test_submit_restores_the_callers_bindings(self):
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        with tempfile.TemporaryDirectory(dir=TEMP) as directory:
            path = Path(directory) / 'measurement.cpp'
            path.write_text(FIXTURE, encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            '-I', ROOT / 'indra/newview', path, '-o', exe],
                           check=True, env=env, timeout=120)
            result = subprocess.run([exe], capture_output=True, text=True, timeout=30, env=env)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
