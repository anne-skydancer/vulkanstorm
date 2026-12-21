# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the scene's actual texture binds and LLRender activation against simulated GL."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
TEMP = ROOT / '.fixture-tmp'
HOST = r'''
#include <cassert>
using U8 = unsigned char;
using S32 = int;
enum { GL_TEXTURE0 = 8, GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T,
       GL_TEXTURE_MAG_FILTER, GL_REPEAT, GL_LINEAR };
#define LL_PROFILE_ZONE_NAMED_CATEGORY_GLTF(name)
constexpr int INVALID_INDEX = -1;
int selected{}, selections{}, binds{}, images[3]{}, wrap[3]{}, writes{};
void glActiveTexture(int index) { selected = index - GL_TEXTURE0; ++selections; }
void glBindTexture(int target, int name) {
    assert(target == GL_TEXTURE_2D); images[selected] = name; ++binds;
}
void glTexParameteri(int target, int option, int value) {
    assert(target == GL_TEXTURE_2D);
    if (option == GL_TEXTURE_WRAP_S) wrap[selected] = value;
    else assert(option == GL_TEXTURE_WRAP_T || option == GL_TEXTURE_MAG_FILTER);
    ++writes;
}
struct LLTexUnit {
    int mIndex;
    int getIndex() const { return mIndex; }
    void activate();
};
struct {
    unsigned mCurrTextureUnitIndex{};
    bool mDirty{};
    LLTexUnit slots[3] = {{0}, {1}, {-1}};
    LLTexUnit* getTexUnit(int i) { return &slots[i]; }
    unsigned getCurrentTexUnitIndex() const { return mCurrTextureUnitIndex; }
    void flush() {}
} gGL;
struct LLViewerTexture { int name; int getTexName() const { return name; } };
struct Texture { int mSource, mSampler; };
struct Sampler { int mWrapS, mWrapT, mMagFilter; };
struct Asset {
    Texture mTextures[2] = {{0, 0}, {1, -1}};
    Sampler mSamplers[1] = {{22, 23, 24}};
    struct Image { LLViewerTexture* mTexture; } mImages[2]{};
};
struct TextureInfo { int mIndex; };
enum class TextureType { Base, Normal, Extra, Inactive };
namespace LLShaderMgr { enum { DIFFUSE_MAP, NORMAL_MAP, METALLIC_ROUGHNESS_MAP, OCCLUSION_MAP, EMISSIVE_MAP }; }
struct LLGLSLShader {
    static LLGLSLShader* sCurBoundShaderPtr;
    int getTextureChannel(int index) { return index == 3 ? -1 : index; }
};
LLGLSLShader shader;
LLGLSLShader* LLGLSLShader::sCurBoundShaderPtr = &shader;
struct GLTFSceneManager {
    int mLastTexture[4] = {-2, -2, -2, -2};
    void bindTexture(Asset&, TextureType, TextureInfo&, LLViewerTexture*);
};
'''
CHECKS = r'''
int main() {
    GLTFSceneManager manager;
    Asset asset;
    LLViewerTexture a{3}, b{5}, fallback{9};
    asset.mImages[0].mTexture = &a;
    asset.mImages[1].mTexture = &b;
    auto apply = [&](TextureType type, int index) {
        TextureInfo info{index};
        manager.bindTexture(asset, type, info, &fallback);
        assert(selected == int(gGL.getCurrentTexUnitIndex()));
    };
    apply(TextureType::Base, 0);
    apply(TextureType::Normal, 1);
    apply(TextureType::Base, 0);
    assert(selections == 2 && binds == 3 && writes == 9);
    assert(images[0] == 3 && images[1] == 5 && wrap[0] == 22 && wrap[1] == GL_REPEAT);
    images[0] = 0; // the driver recycled a deleted texture name
    apply(TextureType::Base, 0);
    assert(images[0] == 3 && binds == 4 && selections == 2);
    gGL.mDirty = true;
    apply(TextureType::Base, 0);
    gGL.mDirty = false;
    assert(selections == 3 && writes == 15);
    asset.mImages[1].mTexture = nullptr;
    apply(TextureType::Normal, 1);
    apply(TextureType::Base, INVALID_INDEX);
    assert(images[1] == 9 && images[0] == 9 && writes == 15);
    a.name = 0;
    apply(TextureType::Base, 0);
    assert(images[0] == 0 && writes == 18);
    apply(TextureType::Extra, INVALID_INDEX);
    assert(images[2] == 9 && selected == 0 && selections == 7);
    apply(TextureType::Inactive, 0);
    assert(binds == 9 && writes == 18 && selections == 7);
}
'''


class SceneUnitTest(unittest.TestCase):
    def test_scene_unit(self):
        def method(path, name):
            source = (ROOT / 'indra' / path).read_text(encoding='utf-8-sig')
            start = source.index('void ' + name + '(')
            return source[start:source.index('\n}', start) + 2] + '\n'

        source = (HOST + method('llrender/llrender.cpp', 'LLTexUnit::activate') +
                  method('newview/gltfscenemanager.cpp', 'GLTFSceneManager::bindTexture') + CHECKS)
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        compiler = shutil.which('clang++') or shutil.which('g++')
        with tempfile.TemporaryDirectory(dir=TEMP) as folder:
            path = Path(folder) / 'scene.cpp'
            path.write_text(source, encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', path, '-o', exe],
                           check=True, env=env, timeout=120)
            subprocess.run([exe], check=True, env=env, timeout=30)


if __name__ == '__main__':
    unittest.main()
