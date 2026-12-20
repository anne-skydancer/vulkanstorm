# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay a shadow invalidation halfway through a LOD face-list expansion."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
TMP = ROOT / '.fixture-tmp/m01'
PREVIOUS = '73a879bf901c940ff3acbec8c7f1e2220e07c1ec'
FEED = 'indra/newview/llshadowdirtyfeed.cpp'


def method(source, signature):
    start = source.index('\n' + signature) + 1
    end = '\n' + ' ' * (len(signature) - len(signature.lstrip())) + '}'
    return source[start:source.index(end, start) + len(end)]


def fixture():
    def read(path):
        return (ROOT / path).read_text(encoding='utf-8-sig')

    def scan(source):
        return method(source, '    bool alpha_face(') + '\n' + method(source, '    bool anyAlphaFace(')

    previous = subprocess.check_output(['git', 'show', f'{PREVIOUS}:{FEED}'], cwd=ROOT, text=True)
    ready = method(read('indra/llprimitive/lltextureentry.h'), '    bool isGLTFRenderMaterialReady(')
    getter = method(read('indra/llprimitive/lltextureentry.cpp'), 'LLGLTFMaterial* LLTextureEntry::getGLTFRenderMaterial(')
    dirty = method(read('indra/newview/llprojectorshadowpool.h'), 'inline bool texturedDirties(')
    return '\n'.join((DOUBLES, ready, '};', getter, dirty, VOLUME, 'namespace previous {',
                      scan(previous), '}', scan(read(FEED)), TEST))


DOUBLES = r"""
#include <cassert>
using U8 = unsigned char;
constexpr int VALPHA = 3;
struct GetterAssertion {};
void llassert(bool valid) { if (!valid) throw GetterAssertion{}; }

template<class T> struct Ptr {
    T* p = nullptr;
    bool notNull() const { return p != nullptr; }
    operator T*() const { return p; }
    T* operator->() const { return p; }
};
struct LLGLTFMaterial {
    enum { ALPHA_MODE_OPAQUE, ALPHA_MODE_BLEND, ALPHA_MODE_MASK };
    U8 mAlphaMode = ALPHA_MODE_OPAQUE;
    bool cleared = false;
    bool isClearedForBaseMaterial() const { return cleared; }
};
struct LLMaterial {
    enum { DIFFUSE_ALPHA_MODE_NONE, DIFFUSE_ALPHA_MODE_BLEND,
           DIFFUSE_ALPHA_MODE_MASK, DIFFUSE_ALPHA_MODE_EMISSIVE };
    U8 mode;
    U8 getDiffuseAlphaMode() const { return mode; }
};
using LLMaterialPtr = Ptr<LLMaterial>;
struct LLTextureEntry {
    struct Color { float mV[4] = {1,1,1,1}; } color;
    LLMaterialPtr legacy;
    LLGLTFMaterial *base = nullptr, *overrides = nullptr;
    Ptr<LLGLTFMaterial> mGLTFRenderMaterial;
    Color getColor() const { return color; }
    LLMaterialPtr getMaterialParams() const { return legacy; }
    LLGLTFMaterial* getGLTFMaterial() const { return base; }
    LLGLTFMaterial* getGLTFMaterialOverride() const { return overrides; }
    LLGLTFMaterial* getGLTFRenderMaterial() const;
"""

VOLUME = r"""
struct LLViewerTexture {
    int channels = 3;
    int getComponents() const { return channels; }
};
struct LLVOVolume {
    LLTextureEntry faces[3];
    LLViewerTexture image;
    U8 getNumTEs() const { return 3; }
    LLTextureEntry* getTE(U8 i) { return &faces[i]; }
    LLViewerTexture* getTEImage(U8) { return &image; }
};
"""

TEST = r"""
int main() {
    LLVOVolume v;
    LLGLTFMaterial opaque, blend{LLGLTFMaterial::ALPHA_MODE_BLEND}, mask{LLGLTFMaterial::ALPHA_MODE_MASK};
    LLGLTFMaterial overrides[3];
    auto check = [&](bool alpha) {
        assert(previous::anyAlphaFace(&v) == alpha);
        assert(anyAlphaFace(&v) == alpha);
    };
    // LLTextureEntry::newCopy copies the base and overrides, leaving the render copy empty.
    // LLViewerObject::setNumTEs resolves face 1 and notifies before resolving face 2.
    for (U8 i=0; i<3; ++i) {
        v.faces[i].base = &opaque;
        v.faces[i].overrides = &overrides[i];
        if (i<2) v.faces[i].mGLTFRenderMaterial.p = &opaque;
    }
    auto& last = v.faces[2];
    assert(!last.isGLTFRenderMaterialReady());
    try { previous::anyAlphaFace(&v); return 1; }
    catch (const GetterAssertion&) {}
    const bool pending = anyAlphaFace(&v);
    assert(pending && texturedDirties(false, pending, true));

    last.mGLTFRenderMaterial.p = &opaque;
    check(false);
    assert(texturedDirties(pending, anyAlphaFace(&v), true));
    assert(!texturedDirties(false, anyAlphaFace(&v), true));
    last.mGLTFRenderMaterial.p = &blend;
    check(true);
    last.mGLTFRenderMaterial.p = &mask;
    check(true);
    last.mGLTFRenderMaterial.p = nullptr;
    last.overrides->cleared = true;
    check(false);
    last.base = &mask;
    check(true);
    last.overrides = nullptr;
    check(true);
    last.base = &opaque;
    check(false);
    last.base = nullptr;
    check(false);
    LLMaterial legacy{LLMaterial::DIFFUSE_ALPHA_MODE_BLEND};
    last.legacy.p = &legacy;
    check(true);
    legacy.mode = LLMaterial::DIFFUSE_ALPHA_MODE_NONE;
    check(false);
    last.color.mV[VALPHA] = 0.5f;
    check(true);
}
"""


if __name__ == '__main__':
    TMP.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TEMP=str(TMP), TMP=str(TMP), TMPDIR=str(TMP))
    with tempfile.TemporaryDirectory(dir=TMP) as work:
        exe = Path(work) / 'shadow_material_test.exe'
        subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-O2', '-x', 'c++', '-', '-o', exe],
                       cwd=work, env=env, text=True, input=fixture(), check=True)
        subprocess.run([exe], cwd=work, env=env, check=True)
    print('Previous getter assertion reproduced. Pending, resolved and legacy shadow checks passed.')
