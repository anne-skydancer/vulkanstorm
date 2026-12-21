# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the viewer's actual Slang measurement pass against a fault-injecting GL driver."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
VIEWER = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp'
DRIVER = r'''
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>

#define LL_HAS_GL46_DEVICE 1
#define LL_WARNS(tag) std::cerr
#define LL_INFOS(tag) std::cout
#define LL_ENDL std::endl
#define LL_GL46_ENTRY(name) (driver.fault != Fault::symbol)
using GLuint = std::uint32_t;
using GLenum = std::uint32_t;
using GLint = int;
using GLchar = char;
constexpr GLenum GL_NO_ERROR = 0, GL_VERTEX_SHADER = 1, GL_FRAGMENT_SHADER = 2,
    GL_COMPILE_STATUS = 3, GL_LINK_STATUS = 4, GL_ACTIVE_UNIFORMS = 5,
    GL_SAMPLER_2D = 6, GL_SAMPLER_2D_MULTISAMPLE = 7;

enum class Fault
{
    none, symbol, program, vertex, fragment, compileVertex, compileFragment,
    link, count, location, size, sampler, alias, unit, missingOutput, swappedOutputs, array
};
struct Driver
{
    Fault fault{};
    bool available = true, active = true, reset = false;
    unsigned creates{}, deletes{}, arrays{}, frees{}, draws{}, stages{}, retired{}, attached{}, links{}, checks{};
    bool program{}, array{};
} driver;
constexpr std::array<GLuint, 4> names{11, 12, 13, 14};

namespace llgeometry
{
bool active() { return driver.active; }
bool available() { return driver.available; }
}
namespace llmeasure
{
// The binding test exercises submit itself. Observe only the handoff here.
void submit(GLuint program, GLuint array, const std::array<GLuint, 4>& images)
{
    assert(driver.available && driver.active && driver.program && driver.array);
    assert(program == 17 && array == 18 && images == names);
    ++driver.draws;
}
}

GLuint glCreateProgram()
{
    assert(driver.available && !driver.program);
    ++driver.creates;
    driver.program = driver.fault != Fault::program;
    return driver.program ? 17 : 0;
}
GLuint glCreateShader(GLenum stage)
{
    assert(driver.program && (stage == GL_VERTEX_SHADER || stage == GL_FRAGMENT_SHADER));
    if ((stage == GL_VERTEX_SHADER && driver.fault == Fault::vertex) ||
        (stage == GL_FRAGMENT_SHADER && driver.fault == Fault::fragment)) return 0;
    driver.stages |= stage;
    return stage;
}
void glShaderSource(GLuint, int n, const char** text, const GLint*) { assert(n == 1 && **text); }
void glCompileShader(GLuint shader) { assert(driver.stages & shader); }
void glGetShaderiv(GLuint shader, GLenum key, GLint* result)
{
    assert(key == GL_COMPILE_STATUS);
    *result = driver.fault != (shader == GL_VERTEX_SHADER ? Fault::compileVertex : Fault::compileFragment);
}
void glAttachShader(GLuint program, GLuint shader)
{
    assert(program == 17 && !(driver.retired & shader));
    driver.attached |= shader;
}
void glDeleteShader(GLuint shader)
{
    assert((driver.stages & shader) && !(driver.retired & shader));
    driver.retired |= shader;
}
void glGetShaderInfoLog(GLuint, int, GLint*, char*) {}
void glGetProgramInfoLog(GLuint, int, GLint*, char*) {}
void glLinkProgram(GLuint program)
{
    assert(program == 17 && driver.attached == 3);
    ++driver.links;
}
void glGetProgramiv(GLuint, GLenum key, GLint* result)
{
    assert(key == GL_LINK_STATUS || key == GL_ACTIVE_UNIFORMS);
    *result = key == GL_LINK_STATUS ? int(driver.fault != Fault::link) : driver.fault == Fault::count ? 5 : 4;
}
void glGetActiveUniform(GLuint, GLuint index, int, GLint*, GLint* size, GLenum* type, char* key)
{
    assert(index < 4);
    // The driver's enumeration order need not match sampler units.
    unsigned unit = (index + 2) % 4;
    key[0] = char('a' + unit);
    key[1] = 0;
    *size = driver.fault == Fault::size ? 2 : 1;
    *type = unit == 3 || driver.fault == Fault::sampler ? GL_SAMPLER_2D : GL_SAMPLER_2D_MULTISAMPLE;
}
GLint glGetUniformLocation(GLuint, const char* key) { return driver.fault == Fault::location ? -1 : *key - 'a'; }
void glGetUniformiv(GLuint, GLint location, GLint* unit)
{
    assert(location >= 0 && location < 4);
    *unit = driver.fault == Fault::unit ? 4 : driver.fault == Fault::alias && location == 1 ? 0 : location;
}
GLint glGetFragDataLocation(GLuint, const char* key)
{
    if (!std::strcmp(key, "entryPointParam_current_colour_0")) return driver.fault == Fault::swappedOutputs ? 1 : 0;
    if (!std::strcmp(key, "entryPointParam_current_auxiliary_0")) return driver.fault == Fault::swappedOutputs ? 0 : 1;
    if (!std::strcmp(key, "entryPointParam_current_mask_0")) return driver.fault == Fault::missingOutput ? -1 : 2;
    return -1;
}
void glCreateVertexArrays(int n, GLuint* array)
{
    assert(n == 1 && !driver.array && driver.program);
    driver.array = driver.fault != Fault::array;
    *array = driver.array ? 18 : 0;
    ++driver.arrays;
}
void glDeleteVertexArrays(int n, const GLuint* array)
{
    assert(n == 1 && *array == 18 && driver.array && driver.available && !driver.reset);
    driver.array = false;
    ++driver.frees;
}
void glDeleteProgram(GLuint program)
{
    assert(program == 17 && driver.program && driver.available && !driver.reset);
    driver.program = false;
    ++driver.deletes;
}
GLenum glGetGraphicsResetStatus()
{
    assert(driver.available);
    ++driver.checks;
    return driver.reset ? 1 : GL_NO_ERROR;
}
'''

CHECKS = r'''
int main()
{
    llmeasure::Pass pass;
    for (auto fault : {Fault::symbol, Fault::program, Fault::vertex, Fault::fragment,
                       Fault::compileVertex, Fault::compileFragment, Fault::link,
                       Fault::count, Fault::location, Fault::size, Fault::sampler, Fault::alias,
                       Fault::unit, Fault::missingOutput, Fault::swappedOutputs, Fault::array})
    {
        driver = {};
        driver.fault = fault;
        pass.prepare();
        driver.fault = Fault::none;
        pass.prepare(); // Failed context attempts must not retry every frame.
        assert(!pass.draw(names) && !driver.draws);
        assert(driver.creates == unsigned(fault != Fault::symbol));
        assert(driver.deletes == unsigned(fault != Fault::symbol && fault != Fault::program));
        assert(!driver.program && !driver.array && driver.stages == driver.retired);
        assert(driver.arrays == unsigned(fault == Fault::array));
        if (fault == Fault::compileVertex || fault == Fault::compileFragment) assert(!driver.links);
        pass.release();
    }

    for (int teardown = 0; teardown != 3; ++teardown)
    {
        driver = {};
        driver.available = false;
        pass.prepare();
        assert(!pass.draw(names) && !driver.creates);
        driver.available = true;
        pass.prepare();
        pass.prepare();
        assert(driver.creates == 1 && driver.arrays == 1 && driver.links == 1 && driver.retired == 3);
        for (unsigned i = 0; i != names.size(); ++i)
        {
            auto invalid = names;
            invalid[i] = 0;
            assert(!pass.draw(invalid));
        }
        driver.active = false; // snapshot or nested view
        assert(!pass.draw(names));
        driver.active = true;
        driver.available = false;
        assert(!pass.draw(names));
        driver.available = true;
        assert(!driver.draws && pass.draw(names) && driver.draws == 1);
        driver.available = teardown != 1;
        driver.reset = teardown == 2;
        pass.release();
        driver.available = true;
        driver.reset = false;
        assert(!pass.draw(names) && driver.draws == 1);
        pass.release();
        assert(driver.checks == unsigned(teardown != 1));
        assert(driver.deletes == unsigned(teardown == 0) && driver.frees == driver.deletes);
        // Simulate a fresh context. No abandoned names may cross this boundary.
        driver = {};
        pass.prepare();
        assert(pass.draw(names) && driver.creates == 1 && driver.draws == 1);
        pass.release();
        assert(!driver.program && !driver.array);
    }
}
'''


class MeasurementLifetimeTest(unittest.TestCase):
    def test_driver_failures_and_release(self):
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        with tempfile.TemporaryDirectory(dir=TEMP) as directory:
            path = Path(directory) / 'measurement.cpp'
            # Keep the actual pass declaration, implementation and generated stages.
            # Quoted includes resolve the GL and viewer substitutes locally.
            for name in ('llviewerprecompiledheaders.h', 'llgeometrydevice.h',
                         'llgl46entry.h', 'llalphameasureinputs.h'):
                (path.parent / name).touch()
            source = (VIEWER / 'llalphameasure.cpp').read_text(encoding='utf-8-sig')
            path.write_text(DRIVER + source + CHECKS, encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            '-I', VIEWER, path, '-o', exe], check=True, env=env, timeout=120)
            result = subprocess.run([exe], capture_output=True, text=True, timeout=30, env=env)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
