# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise production pose storage, bindings and admission with the original shader control."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
RENDER = ROOT / 'indra/llrender'
VIEW = ROOT / 'indra/newview'
TEMP = Path(os.environ.get('TMPDIR', ''))
if TEMP.name != '.fixture-tmp':
    TEMP = ROOT / '.fixture-tmp'
SKIN = VIEW / 'app_settings/shaders/class1/avatar/objectSkinV.glsl'

STUBS = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
using U32 = unsigned;
using U64 = std::uint64_t;
using GLuint = U32;
using GLint = int;
using GLint64 = std::int64_t;
using GLintptr = std::ptrdiff_t;
using GLsizeiptr = std::ptrdiff_t;
using GLbitfield = U32;
enum { GL_MAP_WRITE_BIT = 1, GL_MAP_PERSISTENT_BIT = 2, GL_MAP_COHERENT_BIT = 4,
       GL_SHADER_STORAGE_BUFFER, GL_SHADER_STORAGE_BUFFER_BINDING,
       GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE };
bool failMap = false, enabled = true;
U32 maps{}, deletes{};
std::vector<std::byte> bytes;
void glCreateBuffers(int, U32* name) { *name = 77; }
void glNamedBufferStorage(U32 name, U32 n, const void* p, U32 flags) {
    assert(name == 77 && n == (6u << 20) && !p && flags == 7); bytes.resize(n);
}
void* glMapNamedBufferRange(U32 name, U32 offset, U32 n, U32 flags) {
    assert(name == 77 && !offset && n == bytes.size() && flags == 7);
    ++maps; return failMap ? nullptr : bytes.data();
}
void glDeleteBuffers(int, U32* name) { assert(*name == 77); ++deletes; }
#include "llgeometrypalette.h"
U32 queries{}, binds{};
GLuint indexed = 61;
GLintptr first = 256, length = 768;
int uniform[4]{};
void glGetIntegeri_v(int query, GLuint slot, GLint* result) {
    ++queries;
    assert(query == GL_SHADER_STORAGE_BUFFER_BINDING && slot == 7);
    *result = indexed;
}
void glGetInteger64i_v(int query, GLuint slot, GLint64* result) {
    assert(slot == 7); *result = query == GL_SHADER_STORAGE_BUFFER_START ? first : length;
}
void glBindBuffersBase(int kind, GLuint slot, int n, const GLuint* name) {
    ++binds;
    assert(kind == GL_SHADER_STORAGE_BUFFER && slot == 7 && n == 1);
    indexed = *name; first = length = 0;
}
void glBindBuffersRange(int kind, GLuint slot, int n, const GLuint* name,
                        const GLintptr* start, const GLsizeiptr* size) {
    glBindBuffersBase(kind, slot, n, name); first = *start; length = *size;
}
void glProgramUniform1i(GLuint program, GLint location, GLint value) {
    assert(location == int(program + 10) && program < 4);
    uniform[program] = value;
}
#include "llpalettebuffer.h"
#include "llpalettebinding.h"
#include "palette_reference.h"
namespace llgeometry {
gl46::Palettes ring;
gl46::PaletteBuffer storage;
U64 serial = 1;
Palette uploadPalette(const void* p, const float* values, U32 n) noexcept {
    auto pose = enabled ? ring.upload(p, values, n, serial) : Palette{};
    storage.bind(pose.buffer);
    return pose;
}
}
using LLStaticHashedString = std::string;
struct LLMeshSkinInfo { U64 mHash = 9; };
constexpr U32 gFrameCount = 8, LL_MAX_JOINTS_PER_MESH_OBJECT = 110;
struct LLVOAvatar {
    U32 mFrame = gFrameCount;
    std::vector<int> mMatrixPalette{1,2};
    std::vector<float> mGLMp = std::vector<float>(24, 1.f);
    const LLVOAvatar& updateSkinInfoMatrixPalette(const LLMeshSkinInfo*) { return *this; }
};
struct LLShaderMgr { enum { AVATAR_MATRIX }; };
struct LLGLSLShader {
    U32 mProgramObject;
    float last = -1.f;
    GLint getUniformLocation(const LLStaticHashedString& name) {
        assert(name=="displayPose"); return mProgramObject == 3 ? -1 : int(mProgramObject + 10);
    }
    void uniformMatrix3x4fv(int, U32, bool, const float* values) {
        assert(!uniform[mProgramObject]); last = values[0];
    }
};
namespace llsurface {
struct Bindings {
    U32 mTransformProgram{};
'''

CHECKS = r'''
};
}
int main() {
    using namespace llgeometry;
    std::vector<std::string> lines;
    for (std::string line; std::getline(std::cin, line);) lines.push_back(line + "\n");
    auto invalid = lines;
    invalid.push_back("mat3x4 other = matrixPalette[unknown];\n");
    assert(!pose::adapt(invalid));
    assert(pose::adapt(lines));
    for (const auto& line : lines) std::cout << line;
    LLVOAvatar avatar;
    LLMeshSkinInfo skin;
    LLGLSLShader a{1}, b{2}, plain{3};
    const auto* key = &avatar;
    const auto* data = avatar.mGLMp.data();
    assert(!uploadPalette(key,data,2).buffer && !maps);
    ring.begin(0);
    assert(!uploadPalette(nullptr,data,2).buffer && !uploadPalette(key,nullptr,2).buffer);
    assert(!uploadPalette(key,data,0).buffer && !uploadPalette(key,data,256).buffer && !maps);
    int original{}, changed{};
    {
        llsurface::Bindings list;
        assert(list.skin(a,&avatar,&skin));
        original = uniform[1];
        assert((original & 255) == 2 && indexed == 77 && maps == 1 && a.last == -1.f);
        assert(!std::memcmp(data, bytes.data() + (original >> 8)*48, 96));
        assert(list.skin(b,&avatar,&skin) && uniform[1] == 0 && uniform[2] == original);
        avatar.mGLMp[0] = 2.f;
        assert(list.skin(b,&avatar,&skin));
        changed = uniform[2];
        assert(changed == original + (2 << 8));
        assert(!std::memcmp(data, bytes.data() + (changed >> 8)*48, 96));
        assert(std::memcmp(data, bytes.data() + (original >> 8)*48, 96));
        assert(list.skin(plain,&avatar,&skin) && plain.last == 2.f);
        assert(!uniform[2] && indexed == 77);
        assert(list.skin(a,&avatar,&skin) && uniform[1] == changed);
        avatar.mFrame--;
        assert(!list.skin(a,&avatar,&skin) && !uniform[1] && indexed == 77);
        avatar.mFrame++;
        enabled = false;
        assert(list.skin(a,&avatar,&skin) && a.last == 2.f && !uniform[1]);
        enabled = true;
        assert(list.skin(a,&avatar,&skin) && uniform[1] == changed);
        list.invalidate();
        assert(!uniform[1] && indexed == 77);
        assert(list.skin(b,&avatar,&skin));
    }
    for (int group = 0; group < 2048; ++group) {
        llsurface::Bindings list;
        assert(!uniform[1] && !uniform[2]);
        assert(list.skin(a,&avatar,&skin) && uniform[1] == changed);
    }
    assert(!uniform[1] && queries == 1 && binds == 1 && indexed == 77);
    storage.restore();
    storage.restore();
    assert(binds == 2 && indexed == 61 && first == 256 && length == 768);
    indexed = 0;
    for (serial = 2; serial <= 3; ++serial) {
        ring.begin(0);
        auto p = uploadPalette(key,data,2);
        assert(p.buffer && int(p.selector) != changed);
        storage.restore();
        assert(!indexed);
    }
    serial = 4; ring.begin(0);
    assert(!uploadPalette(key,data,2).buffer); // slice 1 still in flight
    assert(queries == 3 && !indexed);
    {
        llsurface::Bindings list;
        avatar.mGLMp[0] = 4.f;
        assert(list.skin(a,&avatar,&skin) && a.last == 4.f && !uniform[1]);
        avatar.mGLMp.pop_back();
        assert(!list.skin(a,&avatar,&skin));
    }
    serial = 5; ring.begin(2);
    float large[110 * 12]{};
    // Exactly 43,690 complete 48-byte joints fit a slice.
    for (int i = 0; i < 397; ++i) {
        large[0] = float(i);
        assert(uploadPalette(key,large,110).buffer == 77);
    }
    assert(uploadPalette(key,large,20).buffer == 77);
    assert(!uploadPalette(key,large,1).buffer);
    assert(uploadPalette(key,large,20).buffer == 77);
    assert(maps == 1);
    storage.restore();
    ring.close();
    assert(deletes == 1 && !uploadPalette(key,large,1).buffer);
    gl46::Palettes failed;
    failed.begin(5);
    failMap = true;
    assert(!failed.upload(key,large,1,6).buffer && deletes == 2);
    assert(!failed.upload(key,large,1,6).buffer && maps == 2);
}
'''


def adapted_shader(linux=False):
    bindings = (VIEW / 'llsurfacebindings.h').read_text(encoding='utf-8-sig')

    def section(start, end):
        begin = bindings.index(start)
        return bindings[begin:bindings.index(end, begin)]

    platform = '#define LL_LINUX 1\n#define LL_SDL2 1\n' if linux else '#define LL_WINDOWS 1\n'
    source = (platform + STUBS + section('void invalidate()', 'void pbr(') +
              section('bool skin(', '// The viewer\'s uniform4fv') +
              section('struct Pose\n', 'U32 mTransformProgram') + CHECKS)
    TEMP.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
    with tempfile.TemporaryDirectory(dir=TEMP) as directory:
        path = Path(directory) / 'palette.cpp'
        path.write_text(source, encoding='utf-8')
        exe = path.with_suffix('.exe')
        compiler = shutil.which('clang++') or shutil.which('g++')
        subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', RENDER, '-I', VIEW,
                        '-I', Path(__file__).parent, path, '-o', exe], check=True, env=env, timeout=120)
        return subprocess.run([exe], input=SKIN.read_text(), text=True, capture_output=True, check=True,
                              env=env, timeout=20).stdout


class PaletteTest(unittest.TestCase):
    def test_ring_and_bindings(self):
        source = adapted_shader()
        self.assertIn('poseJoints[]', source)
        self.assertIn('matrixPalette[MAX_JOINTS_PER_MESH_OBJECT-1]', source)
        self.assertEqual(source.count('poseJoint(i'), 5)
        self.assertEqual(adapted_shader(linux=True), source)


if __name__ == '__main__':
    unittest.main()
