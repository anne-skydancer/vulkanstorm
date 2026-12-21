# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile all deferred material pass methods with a small cull list and a recording GL backend."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
VIEWER = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp'


def fixture():
    materials = (VIEWER / 'lldrawpoolmaterials.cpp').read_text(encoding='utf-8')
    header = (VIEWER / 'lldrawpool.h').read_text(encoding='utf-8')
    pool = (VIEWER / 'lldrawpool.cpp').read_text(encoding='utf-8')
    # Keep the actual enum order, including forward blends and rigged variants.
    passes = header[header.index('        PASS_MATERIAL,'):header.index('        PASS_GLOW,')]
    end = pool.index('void LLDrawPool::endRenderPass(')
    cleanup = pool[end:pool.index('\n}', end) + 2]
    start = materials.index('namespace\n{\nstruct MaterialPass')
    render = materials.index('void LLDrawPoolMaterials::renderDeferred(', start)
    methods = materials[start:materials.index('\n}', render) + 2]
    return r'''
#include <cassert>
using U32 = unsigned int;
using S32 = int;
using U64 = unsigned long long;
using F32 = float;
using GLint = int;
using GLfloat = float;
#define llassert assert
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_MATERIAL
#define LL_PROFILE_ZONE_NAMED_CATEGORY_MATERIAL(...)

struct LLTexture {};
struct LLVOAvatar {};
struct Matrix { float mMatrix[16]; };
struct LLVector4 {
    float mV[4];
    LLVector4(float a, float b, float c, float d) : mV{a,b,c,d} {}
    bool operator!=(const LLVector4& other) const { return mV[0] != other.mV[0]; }
};
struct LLDrawInfo {
    LLVector4 mSpecColor{0,0,0,0};
    F32 mEnvIntensity = 0, mAlphaMaskCutoff = 0;
    bool mFullbright = false;
    LLTexture *mNormalMap = nullptr, *mSpecularMap = nullptr, *mTexture = nullptr;
    Matrix* mTextureMatrix = nullptr;
    LLVOAvatar* mAvatar = nullptr;
    int mSkinInfo = 0;
};
struct LLCullResult {
    using drawinfo_iterator = LLDrawInfo**;
    static void increment_iterator(drawinfo_iterator& i, drawinfo_iterator) { ++i; }
};
struct LLGLSLShader;
struct Events {
    LLGLSLShader* bound = nullptr;
    int binds = 0, unbinds = 0, palettes = 0, draws = 0;
    int uniforms = 0, textures = 0, active = 7, activations = 0;
    int begins = 0, ends = 0;
} events;
struct LLShaderMgr {
    enum { ENVIRONMENT_INTENSITY, EMISSIVE_BRIGHTNESS, MINIMUM_ALPHA, SPECULAR_COLOR,
           DIFFUSE_MAP, SPECULAR_MAP, BUMP_MAP };
};
struct LLGLSLShader {
    LLGLSLShader* mRiggedVariant = nullptr;
    void unbind() {
        assert(events.bound == this);
        events.bound = nullptr;
        ++events.unbinds;
    }
    int getUniformLocation(int) { assert(events.bound == this); ++events.uniforms; return -1; }
    int enableTexture(int role) {
        assert(events.bound == this);
        ++events.textures;
        return role == LLShaderMgr::DIFFUSE_MAP ? 0 : -1;
    }
} gDeferredMaterialProgram[16], skinned[16];
struct Pipeline {
    U32 expected = 0;
    int size = 0, mTextureMatrixOps = 0;
    LLDrawInfo draws[2];
    LLDrawInfo* list[3] = {&draws[0], &draws[1], nullptr};
    LLDrawInfo** beginRenderMap(U32 type) {
        assert(type == expected);
        ++events.begins;
        return size < 0 ? nullptr : list;
    }
    LLDrawInfo** endRenderMap(U32 type) {
        assert(type == expected);
        ++events.ends;
        return size < 0 ? nullptr : list + size;
    }
    void bindDeferredShader(LLGLSLShader& shader) {
        assert(!events.bound);
        events.bound = &shader;
        ++events.binds;
    }
} gPipeline;

struct LLTexUnit {
    enum { TT_TEXTURE };
    void activate() { events.active = 0; ++events.activations; }
    void bindFast(LLTexture*) {}
    void unbindFast(int) { assert(events.bound); }
};
struct LLRender {
    enum { MM_TEXTURE, MM_MODELVIEW };
    LLTexUnit unit;
    LLTexUnit* getTexUnit(int channel) { assert(channel == 0); return &unit; }
    void matrixMode(int) {}
    void loadMatrix(float*) {}
    void loadIdentity() {}
} gGL;
void glUniform1f(int, float) { assert(false); }
void glUniform4fv(int, int, float*) { assert(false); }
bool uploadMatrixPalette(LLVOAvatar*, int, const LLVOAvatar*&, U64&, bool&) {
    ++events.palettes;
    return true;
}
void applyModelMatrix(LLDrawInfo&) {}
namespace llgeometry {
bool inGBuffer() { return true; }
void drawIndexed(LLDrawInfo& info, bool deferred) {
    assert(deferred && events.bound && events.draws < gPipeline.size);
    assert(&info == gPipeline.list[events.draws]);
    ++events.draws;
}
}

struct LLDrawPool { void endRenderPass(S32); };
''' + cleanup + r'''
struct LLRenderPass : LLDrawPool {
    enum { OTHER_PASS = 40,
''' + passes + r'''
    };
};
struct LLDrawPoolMaterials : LLRenderPass {
    LLGLSLShader* mShader = nullptr;
    S32 getNumDeferredPasses();
    void beginDeferredPass(S32);
    void renderDeferred(S32);
    void endDeferredPass(S32);
};
''' + methods + r'''

int main() {
    for (int i = 0; i < 16; ++i) gDeferredMaterialProgram[i].mRiggedVariant = &skinned[i];
    LLDrawPoolMaterials pool;
    assert(pool.getNumDeferredPasses() == 24);
    for (int pass = 0; pass < 24; ++pass) {
        // LLMaterial::getShaderMask reserves low bits 0/2/3 for opaque,
        // masked and emissive. Each map has a static then a rigged list.
        const int alpha[] = {0, 2, 3};
        const int slot = pass % 12;
        const int shader = 4 * (slot / 3) + alpha[slot % 3];
        const bool rigged = pass >= 12;
        auto* expected = rigged ? &skinned[shader] : &gDeferredMaterialProgram[shader];
        gPipeline.expected = LLRenderPass::PASS_MATERIAL + 2 * shader + int(rigged);
        // Skip directly after a populated pass to detect stale shader reuse.
        // A missing cull result during snapshots returns two null iterators.
        for (int size = 2; size >= -1; --size) {
            events = {};
            gPipeline.size = size;
            const int count = size > 0 ? size : 0;
            pool.beginDeferredPass(pass);
            assert(events.bound == (count ? expected : nullptr));
            pool.renderDeferred(pass);
            assert(events.draws == count && events.palettes == (rigged ? count : 0));
            assert(events.begins >= 1 && events.ends == events.begins);
            assert((events.uniforms > 0) == (count > 0));
            assert((events.textures > 0) == (count > 0));
            if (!count) assert(events.begins == 1);
            events.active = 7;
            pool.endDeferredPass(pass);
            assert(events.active == 0 && events.activations == 1);
            assert(!events.bound && events.binds == (count ? 1 : 0) && events.unbinds == events.binds);
        }
    }
}
'''


class MaterialPass(unittest.TestCase):
    def test_static_and_rigged_passes(self):
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        compiler = os.environ.get('CXX') or shutil.which('cl.exe') or shutil.which('g++') or 'clang++'
        with tempfile.TemporaryDirectory(dir=TEMP, prefix='material-pass-') as name:
            work = Path(name)
            source = work / 'material.cpp'
            source.write_text(fixture(), encoding='utf-8')
            exe = work / 'material.exe'
            # The original LLDrawPool::endRenderPass ignores its pass argument.
            if Path(compiler).stem.lower() in ('cl', 'clang-cl'):
                args = ['/nologo', '/std:c++17', '/EHsc', '/W4', '/WX', '/wd4100', '/Fe:' + str(exe)]
            else:
                args = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-o', exe]
            subprocess.run([compiler, *args, source], cwd=work, env=env, check=True, timeout=60)
            subprocess.run([exe], cwd=work, env=env, check=True, timeout=10)


if __name__ == '__main__':
    unittest.main()
