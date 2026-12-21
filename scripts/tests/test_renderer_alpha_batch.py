# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual transparent draw walker and material checks without a GL driver."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
VIEWER = ROOT / 'indra/newview'
TEMP = ROOT / '.fixture-tmp'
STUBS = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
using U32 = std::uint32_t;
using S32 = std::int32_t;
constexpr S32 S32_MAX = INT32_MAX;
constexpr U32 LL_NUM_TEXTURE_LAYERS = 32, VALPHA = 3, FACE_DO_NOT_BATCH_TEXTURES = 255;
namespace LLRender { enum { TRIANGLES, BF_SOURCE_ALPHA, BF_ONE_MINUS_SOURCE_ALPHA }; }
namespace LLShaderMgr { enum { DIFFUSE_MAP, BUMP_MAP, SPECULAR_MAP, EMISSIVE_MAP }; }
enum { ALPHA_OIT_NONE, ALPHA_ST_ALPHA, ALPHA_ST_DEPTH, ALPHA_ST_ACCUM };
template<class T> struct Ref {
    T* p{};
    Ref(T* obj = nullptr) : p(obj) {}
    T* get() const { return p; }
    operator T*() const { return p; }
    const T& operator*() const { return *p; }
    const T* operator->() const { return p; }
};
struct LLTexUnit {
    enum { TT_TEXTURE = 1 };
    U32 name{}, type = TT_TEXTURE;
    U32 getCurrTexture() const { return name; }
    U32 getCurrType() const { return type; }
};
struct {
    LLTexUnit slots[LL_NUM_TEXTURE_LAYERS];
    LLTexUnit* getTexUnit(U32 i) { assert(i < LL_NUM_TEXTURE_LAYERS); return &slots[i]; }
} gGL;
struct LLViewerTexture {
    U32 name;
    const LLViewerTexture* getGLTexture() const { return this; }
    U32 getTexName() const { return name; }
};
struct LLViewerFetchedTexture : LLViewerTexture {
    int discard = 0;
    static inline Ref<LLViewerFetchedTexture> sWhiteImagep, sFlatNormalImagep;
    int getDiscardLevel() const { return discard; }
};
struct LLGLTFMaterial {
    enum { ALPHA_MODE_BLEND = 1 };
    int mAlphaMode = ALPHA_MODE_BLEND;
    Ref<LLViewerFetchedTexture> mBaseColorTexture, mEmissiveTexture, mNormalTexture, mMetallicRoughnessTexture;
};
struct LLGLSLShader {
    struct { S32 mIndexedTextureChannels = 4; } mFeatures;
    std::vector<int> mTexture{0, 1, 2, 3};
    int getTextureChannel(U32 role) const { return mTexture.at(role); }
};
struct Source { U32 vertices = 1, indices = 2, type = 3, stride = 2; };
std::vector<U32> issued, batches;
bool decline = false;
struct LLVertexBuffer {
    enum { TYPE_EMISSIVE };
    bool pooled = true, glow = false;
    U32 mask = 1;
    Source source;
    bool volume() const { return pooled; }
    bool hasDataType(int) const { return glow; }
    U32 getNumVerts() const { return 64; }
    U32 getNumIndices() const { return 512; }
    U32 getTypeMask() const { return mask; }
    Source elementSource() const { return source; }
    void setBuffer() {}
    void drawRange(int, U32, U32, U32, U32 offset) { issued.push_back(offset); }
};
struct LLDrawInfo {
    Ref<LLVertexBuffer> mVertexBuffer;
    U32 mStart{}, mEnd = 2, mCount = 3, mOffset{};
    Ref<int> mAvatar, mSkinInfo, mMaterial;
    Ref<LLGLTFMaterial> mGLTFMaterial;
    int *mModelMatrix{}, *mTextureMatrix{}, *mNormalMapMatrix{}, *mSpecularMapMatrix{};
    Ref<LLViewerTexture> mTexture, mNormalMap, mSpecularMap;
    std::vector<Ref<LLViewerTexture>> mTextureList;
    U32 mFaceTextureUnits{};
    int mBlendFuncSrc = LLRender::BF_SOURCE_ALPHA, mBlendFuncDst = LLRender::BF_ONE_MINUS_SOURCE_ALPHA;
    U32 mShaderMask{}, mStochasticRank{}, mStochasticSeed = 0xff000001u, mDiffuseAlphaMode{};
    bool mFullbright{}, mHasGlow{};
    float mEnvIntensity{}, mAlphaMaskCutoff{};
    struct { float mV[4]{}; } mSpecColor;
};
namespace llgeometry {
struct Draw { LLVertexBuffer* buffer; U32 start, end, count, offset; };
bool submit(const Draw& d) {
    if (decline) return false;
    issued.push_back(d.offset);
    return true;
}
bool submitBatch(const Draw* draws, U32 count) {
    batches.push_back(count);
    if (decline) return false;
    for (U32 i = 0; i < count; ++i) submit(draws[i]);
    return true;
}
}
'''

ISSUE = r'''
struct Motion {
    U32 submitted = 0;
    void submit(LLGLSLShader&, LLDrawInfo* const* first, U32 count, bool verified) {
        assert(issued.empty() && batches.empty() && submitted == 0);
        assert(first && count > 0 && count <= 32 && (count == 1 || verified));
        submitted = count;
    }
};
struct { Motion mAlphaSTMotion; } gPipeline;

U32 issue(const std::vector<LLDrawInfo*>& draw_info, LLGLSLShader* current_shader,
          int oit_phase, bool use_device = true) {
    issued.clear();
    batches.clear();
    auto k = draw_info.begin();
    auto& params = **k;
    const bool alpha_only_pass = oit_phase == ALPHA_ST_ALPHA || oit_phase == ALPHA_ST_DEPTH;
    const bool motion = oit_phase == ALPHA_ST_ALPHA;
    gPipeline.mAlphaSTMotion.submitted = 0;
'''

CHECKS = r'''
    assert(gPipeline.mAlphaSTMotion.submitted == (motion ? issued.size() : 0));
    return U32(k - draw_info.begin() + 1);
}
int main() {
    LLGLSLShader shader;
    LLViewerFetchedTexture tex{{11}}, normal{{12}}, spec{{13}}, emit{{14}}, white{{15}}, flat{{16}};
    LLViewerFetchedTexture::sWhiteImagep = &white;
    LLViewerFetchedTexture::sFlatNormalImagep = &flat;
    for (U32 i = 0; i < 4; ++i) gGL.slots[i].name = 11 + i;
    LLVertexBuffer a, b;
    LLDrawInfo head;
    head.mVertexBuffer = &a;
    head.mTexture = &tex;
    int avatar{}, skin{}, other{}, material{};
    auto pair = [&](U32 count, int phase = ALPHA_ST_ACCUM, bool device = true) {
        LLDrawInfo next = head;
        next.mVertexBuffer = &b;
        next.mOffset = 6;
        assert(issue({&head, &next}, &shader, phase, device) == count);
        assert(issued.size() == count && issued[0] == 0 && (count == 1 || issued[1] == 6));
        assert(batches.size() == count - 1);
    };
    auto reject = [&](auto change) {
        LLDrawInfo next = head;
        next.mVertexBuffer = &b;
        next.mOffset = 6;
        change(next);
        assert(issue({&head, &next}, &shader, ALPHA_ST_DEPTH) == 1);
        assert(issued.size() == 1 && issued.front() == 0 && batches.empty());
    };
    pair(2, ALPHA_OIT_NONE);
    pair(1, ALPHA_ST_ACCUM, false);
    head.mAvatar = &avatar;
    pair(1); // incomplete pose
    head.mSkinInfo = &skin;
    for (int pass : {ALPHA_OIT_NONE, ALPHA_ST_ALPHA, ALPHA_ST_DEPTH, ALPHA_ST_ACCUM}) pair(2, pass);
    reject([&](auto& d) { d.mSkinInfo = &other; });
    reject([&](auto& d) { d.mAvatar = &other; });
    reject([&](auto& d) { d.mModelMatrix = &other; });
    reject([&](auto& d) { d.mTextureMatrix = &other; });
    reject([&](auto& d) { d.mNormalMapMatrix = &other; });
    reject([&](auto& d) { d.mTexture = &normal; });
    reject([](auto& d) { d.mBlendFuncSrc = 0; });
    reject([](auto& d) { d.mBlendFuncDst = 0; });
    reject([](auto& d) { d.mStochasticSeed++; }); // distinct even if both round to the same float
    reject([](auto& d) { d.mStochasticRank++; });
    reject([](auto& d) { d.mFullbright = true; });
    reject([](auto& d) { d.mHasGlow = true; });
    reject([](auto& d) { d.mCount = 0; });
    reject([](auto& d) { d.mOffset = 511; });
    reject([](auto& d) { d.mVertexBuffer = nullptr; });
    b.source.indices++; pair(1); b.source.indices--;
    b.source.vertices++; pair(1); b.source.vertices--;
    b.source.stride++; pair(1); b.source.stride--;
    b.mask++; pair(1); b.mask--;
    b.pooled = false; pair(1); b.pooled = true;
    a.glow = true; pair(1); a.glow = false;
    b.glow = true; pair(1); b.glow = false;
    head.mTextureList = {&tex, &normal};
    pair(2);
    for (S32 channels : {-1, 0, 1, 2}) {
        shader.mFeatures.mIndexedTextureChannels = channels;
        pair(channels == 2 ? 2 : 1);
    }
    shader.mFeatures.mIndexedTextureChannels = 4;
    reject([](auto& d) { d.mTextureList.pop_back(); });
    head.mTextureList[1] = nullptr; pair(1); // unreported
    publish(&head, FACE_DO_NOT_BATCH_TEXTURES);
    assert(head.mFaceTextureUnits == 1u);
    pair(2); // unit zero, hole at one
    reject([](auto& d) { publish(&d, 1); });
    reject([](auto& d) { d.mFaceTextureUnits = 0; });
    publish(&head, 1); pair(1); // referenced missing slot
    head.mTextureList = {nullptr, &normal, nullptr, &emit};
    head.mFaceTextureUnits = 0;
    publish(&head, 1);
    publish(&head, 3);
    pair(2, ALPHA_ST_DEPTH);
    shader.mFeatures.mIndexedTextureChannels = 3; pair(1);
    shader.mFeatures.mIndexedTextureChannels = 4;
    gGL.slots[3].name = 14 + 1; pair(1); gGL.slots[3].name = 14;
    publish(&head, 4); pair(1); // used bit extends beyond list
    head.mTextureList.assign(32, nullptr);
    head.mTextureList.back() = &tex;
    gGL.slots[31].name = 11;
    head.mFaceTextureUnits = 0;
    publish(&head, 31); pair(1);
    shader.mFeatures.mIndexedTextureChannels = 32; pair(2);
    head.mTextureList.push_back(nullptr); pair(1);
    head.mTextureList.pop_back();
    publish(&head, 32); pair(1);
    shader.mFeatures.mIndexedTextureChannels = 4;
    head.mFaceTextureUnits = 0;
    head.mTextureList.clear();
    tex.name = 0; pair(1); tex.name = 11;
    gGL.slots[0].type = 0; pair(1); gGL.slots[0].type = LLTexUnit::TT_TEXTURE;
    head.mMaterial = &material;
    head.mNormalMap = &normal;
    head.mSpecularMap = &spec;
    head.mSpecColor.mV[3] = .7f;
    pair(2, ALPHA_ST_DEPTH);
    reject([&](auto& d) { d.mMaterial = &other; });
    reject([&](auto& d) { d.mNormalMap = &emit; });
    reject([](auto& d) { d.mSpecularMap = nullptr; });
    reject([](auto& d) { d.mShaderMask++; });
    reject([](auto& d) { d.mSpecColor.mV[2] += .2f; });
    reject([](auto& d) { d.mEnvIntensity += .2f; });
    reject([](auto& d) { d.mAlphaMaskCutoff += .2f; });
    gGL.slots[2].name = 0; pair(1, ALPHA_ST_DEPTH);
    head.mFullbright = true;
    head.mSpecColor.mV[3] = 0.f;
    pair(2, ALPHA_ST_DEPTH); // no glare in this alpha-only pass
    pair(1, ALPHA_ST_ACCUM);
    gGL.slots[2].name = 13;
    head.mMaterial = nullptr;
    head.mFullbright = false;
    LLGLTFMaterial pbr, otherPbr;
    pbr.mBaseColorTexture = &tex;
    pbr.mNormalTexture = &normal;
    pbr.mMetallicRoughnessTexture = &spec;
    pbr.mEmissiveTexture = &emit;
    head.mGLTFMaterial = &pbr;
    head.mTexture = nullptr;
    pair(2);
    reject([&](auto& d) { d.mGLTFMaterial = &otherPbr; });
    reject([&](auto& d) { d.mTexture = &tex; });
    normal.discard = 5; pair(1); normal.discard = 0;
    pbr.mAlphaMode = 0; pair(1); pbr.mAlphaMode = LLGLTFMaterial::ALPHA_MODE_BLEND;
    head.mTexture = &tex; pair(1);
    gGL.slots[3].name = 11; pair(2); // media supplies base and emission
    shader.mTexture[3] = -1; pair(2);
    shader.mTexture[0] = -1; pair(1);
    shader.mTexture[0] = 0;
    pbr.mNormalTexture = nullptr; pair(1);
    gGL.slots[1].name = 16; pair(2);

    std::vector<LLDrawInfo> rows(65, head);
    std::vector<LLDrawInfo*> ordered;
    for (U32 i = 0; i < rows.size(); ++i) {
        rows[i].mOffset = i * 3;
        rows[i].mStochasticSeed += i;
        ordered.push_back(&rows[i]);
    }
    // The solid caller must explicitly opt into palette sharing.
    auto same = [](const LLDrawInfo&, const LLDrawInfo&) { return true; };
    assert(llgeometry::drawAdjacent(ordered.begin(), ordered.end(), same) == 1);
    assert((llgeometry::drawAdjacent<64, true>(ordered.begin(), ordered.end(), same) == 64));
    for (bool fallback : {false, true}) {
        decline = fallback;
        assert(issue(ordered, &shader, ALPHA_ST_ALPHA) == 32);
        assert(gPipeline.mAlphaSTMotion.submitted == 32);
        assert(issue(ordered, &shader, ALPHA_ST_ACCUM) == 32);
        assert(batches.size() == 1 && batches.front() == 32 && issued.size() == 32);
        for (U32 i = 0; i < issued.size(); ++i) assert(issued[i] == 3*i);
        assert(issue(ordered, &shader, ALPHA_ST_DEPTH) == 1);
        rows[1].mStochasticSeed = rows[0].mStochasticSeed;
        assert(issue(ordered, &shader, ALPHA_ST_DEPTH) == 2);
        rows[1].mStochasticSeed++;
    }
}
'''


class AlphaBatchTest(unittest.TestCase):
    def test_order_and_compatibility(self):
        alpha = (VIEWER / 'lldrawpoolalpha.cpp').read_text(encoding='utf-8-sig')
        volume = (VIEWER / 'llvovolume.cpp').read_text(encoding='utf-8-sig')
        pos = volume.index('const U32 unit = index == FACE_DO_NOT_BATCH_TEXTURES')
        publication = volume[pos:volume.index('llassert(info->mGLTFMaterial', pos)]
        walker = (VIEWER / 'llgeometrydraw.h').read_text(encoding='utf-8-sig')

        def section(first, after):
            start = alpha.index(first)
            return alpha[start:alpha.index(after, start)]

        source = (STUBS + 'void publish(LLDrawInfo* info, U32 index) {\n' + publication + '}\n' +
                  walker[walker.index('namespace llgeometry\n'):] +
                  section('static bool alphaOnlyCanGlare(', '// </Vulkanstorm>') +
                  section('static bool batchableAlpha(', 'static void setCoverageSeed(') +
                  section('static bool sameAlphaBindings(', '// <FS> void LLDrawPoolAlpha::renderAlpha(') +
                  ISSUE + section('if (use_device && current_shader && k + 1', 'stop_glerror();') + CHECKS)
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        with tempfile.TemporaryDirectory(dir=TEMP) as directory:
            path = Path(directory) / 'alpha.cpp'
            path.write_text(source, encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', path, '-o', exe],
                           check=True, env=env, timeout=120)
            result = subprocess.run([exe], capture_output=True, text=True, timeout=30, env=env)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
