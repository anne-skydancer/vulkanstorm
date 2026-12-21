# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the PBR and rigged list walkers against a recording CPU draw device."""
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
#include <iostream>
#include <vector>
using U32 = std::uint32_t;
using U64 = std::uint64_t;
using S32 = std::int32_t;
using F32 = float;
using GLfloat = float;
constexpr U32 LL_NUM_TEXTURE_LAYERS = 32, LL_MAX_JOINTS_PER_MESH_OBJECT = 110, gFrameCount = 21;
constexpr S32 S32_MAX = INT32_MAX;
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_AVATAR
#define LL_PROFILE_ZONE_NAMED_CATEGORY_DRAWPOOL(name)
#define LL_WARNS_ONCE() std::cerr
#define LL_ENDL std::endl
#define llassert assert
template<class T> struct Ref {
    T* p{};
    Ref(T* obj = nullptr) : p(obj) {}
    T* get() const { return p; }
    operator T*() const { return p; }
    T& operator*() const { return *p; }
    T* operator->() const { return p; }
    bool notNull() const { return p; }
};
struct Events {
    std::vector<U32> issued, batches, palette;
    int materials = 0, original = 0, fallback = 0, matrices = 0;
    U32 pose = 0;
    bool animated = false, doubleSided = false;
} events;
constexpr int GL_CULL_FACE = 1;
struct LLGLDisable {
    LLGLDisable(int mode) { events.doubleSided = mode != 0; }
    ~LLGLDisable() { events.doubleSided = false; }
};
namespace LLRender { enum { TRIANGLES }; }
struct LLShaderMgr {
    enum { DIFFUSE_MAP, BUMP_MAP, SPECULAR_MAP, EMISSIVE_MAP, AVATAR_MATRIX, MINIMUM_ALPHA,
           ROUGHNESS_FACTOR, METALLIC_FACTOR, EMISSIVE_COLOR, TEXTURE_BASE_COLOR_TRANSFORM,
           TEXTURE_NORMAL_TRANSFORM, TEXTURE_METALLIC_ROUGHNESS_TRANSFORM, TEXTURE_EMISSIVE_TRANSFORM };
};
using LLViewerShaderMgr = LLShaderMgr;
struct LLTexUnit {
    enum { TT_TEXTURE = 1 };
    U32 name = 0, type = TT_TEXTURE;
    U32 getCurrTexture() const { return name; }
    U32 getCurrType() const { return type; }
};
struct {
    LLTexUnit slots[LL_NUM_TEXTURE_LAYERS];
    LLTexUnit* getTexUnit(U32 i) { assert(i < LL_NUM_TEXTURE_LAYERS); return &slots[i]; }
} gGL;
struct LLViewerTexture {
    U32 name;
    int discard = 0;
    U32 getTexName() const { return name; }
    int getDiscardLevel() const { return discard; }
};
struct LLViewerFetchedTexture {
    static inline Ref<LLViewerTexture> sWhiteImagep, sFlatNormalImagep;
};
struct LLGLTFMaterial {
    enum { GLTF_TEXTURE_INFO_BASE_COLOR, GLTF_TEXTURE_INFO_NORMAL, GLTF_TEXTURE_INFO_METALLIC_ROUGHNESS,
           GLTF_TEXTURE_INFO_EMISSIVE, GLTF_TEXTURE_INFO_COUNT, ALPHA_MODE_MASK };
    struct TextureTransform {
        using Pack = F32[8];
        void getPacked(Pack& value) const { std::memset(value, 0, sizeof(value)); }
    } mTextureTransform[GLTF_TEXTURE_INFO_COUNT];
};
struct LLFetchedGLTFMaterial : LLGLTFMaterial {
    Ref<LLViewerTexture> mBaseColorTexture, mNormalTexture, mMetallicRoughnessTexture, mEmissiveTexture;
    bool mDoubleSided = false;
    int mAlphaMode = 0;
    F32 mAlphaCutoff = 0, mRoughnessFactor = 0, mMetallicFactor = 0;
    struct { F32 mV[3]{}; } mEmissiveColor;
    void bind(LLViewerTexture*) { ++events.original; }
};
struct LLGLSLShader {
    static inline LLGLSLShader* sCurBoundShaderPtr;
    U32 mProgramObject = 1;
    std::vector<S32> mTexture{0, 3, 1, 2};
    S32 getTextureChannel(S32 role) const { return mTexture.at(role); }
    void bindTexture(S32 role, LLViewerTexture* texture) {
        S32 lane = getTextureChannel(role);
        if (lane < 0) return;
        // A missing texture binds a different GL name until the next attempt.
        gGL.getTexUnit(lane)->name = texture->name ? texture->name : 99;
    }
    void uniform1f(S32 role, F32) { if (role == LLShaderMgr::MINIMUM_ALPHA) ++events.materials; }
    void uniform3fv(S32, int, const F32*) {}
    void uniform4fv(S32, int, const F32*) {}
    void uniformMatrix3x4fv(S32, U32 count, bool, const F32* data) {
        assert(count == 1);
        events.pose = U32(data[0]);
        events.palette.push_back(events.pose);
    }
} shader;
struct LLMeshSkinInfo { U64 mHash; };
struct LLVOAvatar {
    struct MatrixPaletteCache {
        U32 mFrame = gFrameCount;
        std::vector<U32> mMatrixPalette{1};
        std::vector<F32> mGLMp = std::vector<F32>(12);
    } cache;
    U32 id = 0;
    const MatrixPaletteCache& updateSkinInfoMatrixPalette(const LLMeshSkinInfo* skin) {
        cache.mGLMp[0] = F32(id + skin->mHash);
        return cache;
    }
};
void record(U32 offset) {
    events.issued.push_back(offset);
    if (events.pose) events.palette.push_back(events.pose);
}
struct LLVertexBuffer {
    struct Source { U32 vertices = 1, indices = 2, type = 3, stride = 2; } source;
    bool pooled = true;
    U32 mask = 1;
    bool volume() const { return pooled; }
    U32 getNumVerts() const { return 64; }
    U32 getNumIndices() const { return 512; }
    U32 getTypeMask() const { return mask; }
    Source elementSource() const { return source; }
    void setBuffer() {}
    void drawRange(int, U32, U32, U32, U32 offset) { ++events.fallback; record(offset); }
};
struct LLDrawInfo {
    Ref<LLVertexBuffer> mVertexBuffer;
    Ref<LLFetchedGLTFMaterial> mGLTFMaterial;
    Ref<LLViewerTexture> mTexture;
    LLVOAvatar* mAvatar{};
    LLMeshSkinInfo* mSkinInfo{};
    int *mTextureMatrix{}, *mModelMatrix{};
    U32 mStart = 0, mEnd = 2, mCount = 3, mOffset = 0;
};
struct LLCullResult {
    using drawinfo_iterator = LLDrawInfo**;
    static void increment_iterator(drawinfo_iterator& i, drawinfo_iterator end) {
        assert(i < end); ++i;
    }
};
struct LLPipeline {
    static inline bool sShadowRender{}, sImpostorRender{}, sRenderingHUDs{}, sReflectionRender{};
    std::vector<LLDrawInfo*> list;
    LLDrawInfo** beginRenderMap(U32) { return list.data(); }
    LLDrawInfo** endRenderMap(U32) { return list.empty() ? list.data() : list.data() + list.size(); }
} gPipeline;
void setup_texture_matrix(LLDrawInfo& d) {
    assert(!events.animated);
    if (d.mTextureMatrix) { events.animated = true; ++events.matrices; }
}
void teardown_texture_matrix(LLDrawInfo& d) {
    assert(events.animated == bool(d.mTextureMatrix)); events.animated = false;
}
struct LLRenderPass {
    static void applyModelMatrix(LLDrawInfo&) {}
    static void pushUntexturedBatch(LLDrawInfo&);
    static void pushUntexturedRiggedBatches(U32);
    static void pushGLTFBatch(LLDrawInfo&);
    static void pushGLTFBatches(U32);
    static void pushRiggedGLTFBatch(LLDrawInfo&, const LLVOAvatar*&, U64&, bool&);
    static void pushRiggedGLTFBatches(U32);
    static bool uploadMatrixPalette(LLVOAvatar*, const LLMeshSkinInfo*, const LLVOAvatar*&, U64&, bool&);
};
namespace llgeometry {
struct Draw { LLVertexBuffer* buffer; U32 start, end, count, offset; };
bool enabled = true, declineBatch = false, declineSingle = false;
bool active() { return enabled; }
bool inGBuffer() { return enabled; }
bool submit(const Draw& d) {
    if (declineSingle) return false;
    record(d.offset); return true;
}
bool submitBatch(const Draw* draws, U32 count) {
    assert(enabled && count >= 2 && count <= 64 && !events.animated);
    events.batches.push_back(count);
    if (declineBatch) return false;
    for (U32 i = 0; i < count; ++i) record(draws[i].offset);
    return true;
}
}
'''

CHECKS = r'''
int main() {
    LLGLSLShader::sCurBoundShaderPtr = &shader;
    LLViewerTexture white{1}, flat{2}, base{3}, normal{4}, orm{5}, glow{6}, media{7};
    LLViewerFetchedTexture::sWhiteImagep = &white;
    LLViewerFetchedTexture::sFlatNormalImagep = &flat;
    LLFetchedGLTFMaterial material;
    material.mBaseColorTexture = &base;
    material.mNormalTexture = &normal;
    material.mMetallicRoughnessTexture = &orm;
    material.mEmissiveTexture = &glow;
    LLFetchedGLTFMaterial other = material;
    other.mDoubleSided = true;
    LLVertexBuffer a, b;
    LLDrawInfo x;
    x.mGLTFMaterial = &material;
    x.mVertexBuffer = &a;
    LLDrawInfo y = x;
    y.mOffset = 3;
    y.mVertexBuffer = &b;
    int matrix{};
    auto pair = [&](bool batched, bool device = true) {
        events = {};
        gPipeline.list = {&x, &y};
        LLRenderPass::pushGLTFBatches(0);
        assert((events.issued == std::vector<U32>{0, 3}));
        assert(events.batches.size() == unsigned(batched));
        assert(events.original == (device ? 0 : 2));
        assert(events.materials == (device ? (batched ? 1 : 2) : 0));
        assert(!events.animated && !events.doubleSided);
    };
    LLRenderPass::pushGLTFBatches(0);
    pair(true);
    assert(pbrImagesReady(material, shader));
    shader.mTexture.pop_back();
    assert(!pbrImagesReady(material, shader)); // absent role, distinct from an inactive sampler
    shader.mTexture.push_back(2);
    for (auto& lane : shader.mTexture) {
        auto* slot = gGL.getTexUnit(lane);
        slot->type = 0; assert(!pbrImagesReady(material, shader)); slot->type = LLTexUnit::TT_TEXTURE;
        ++slot->name; assert(!pbrImagesReady(material, shader)); --slot->name;
        const auto old = lane;
        lane = LL_NUM_TEXTURE_LAYERS; assert(!pbrImagesReady(material, shader));
        lane = -1; pair(&lane == &shader.mTexture[LLShaderMgr::EMISSIVE_MAP]);
        lane = old;
    }
    for (auto* tex : {&base, &normal, &orm, &glow}) {
        U32 saved = tex->name;
        tex->name = 0; pair(false);
        tex->name = saved; pair(true);
    }
    normal.discard = 5; pair(true); assert(gGL.slots[3].name == flat.name);
    normal.discard = 4; pair(true); assert(gGL.slots[3].name == normal.name);
    LLFetchedGLTFMaterial defaults;
    x.mGLTFMaterial = y.mGLTFMaterial = &defaults;
    pair(true);
    assert(gGL.slots[0].name == white.name && gGL.slots[3].name == flat.name);
    x.mGLTFMaterial = &material; y.mGLTFMaterial = &other; pair(false);
    y.mGLTFMaterial = &material;
    for (auto* row : {&x, &y}) {
        row->mTexture = &media; pair(false); row->mTexture = nullptr;
        row->mTextureMatrix = &matrix; pair(false); assert(events.matrices == 1); row->mTextureMatrix = nullptr;
        row->mModelMatrix = &matrix; pair(false); row->mModelMatrix = nullptr;
    }
    b.pooled = false; pair(false); b.pooled = true;
    ++b.source.indices; pair(false); --b.source.indices;
    for (auto* flag : {&LLPipeline::sShadowRender, &LLPipeline::sImpostorRender,
                       &LLPipeline::sRenderingHUDs, &LLPipeline::sReflectionRender}) {
        *flag = true; pair(false, false); *flag = false;
    }
    llgeometry::enabled = false; pair(false, false); llgeometry::enabled = true;

    // More than two full runs. A declined batch consumes the whole run
    // exactly once even if its direct device draws decline too.
    std::vector<LLDrawInfo> rows(129, x);
    gPipeline.list.clear();
    for (U32 i = 0; i < rows.size(); ++i) {
        rows[i].mOffset = i * 3;
        gPipeline.list.push_back(&rows[i]);
    }
    for (int route = 0; route < 3; ++route) {
        llgeometry::declineBatch = route != 0;
        llgeometry::declineSingle = route == 2;
        events = {};
        LLRenderPass::pushGLTFBatches(0);
        assert((events.batches == std::vector<U32>{64, 64}));
        assert(events.materials == 3 && events.issued.size() == rows.size());
        assert(events.fallback == (route == 2 ? 129 : 0));
        for (U32 i = 0; i < rows.size(); ++i) assert(events.issued[i] == 3 * i);
    }
    llgeometry::declineBatch = llgeometry::declineSingle = false;

    // An invalid range must interrupt the run without swallowing its successor.
    gPipeline.list.resize(4);
    rows[1].mOffset = 511;
    events = {};
    LLRenderPass::pushGLTFBatches(0);
    assert((events.issued == std::vector<U32>{0, 6, 9}));
    assert((events.batches == std::vector<U32>{2}));
    rows[1].mOffset = 3;

    LLVOAvatar first, second;
    first.id = 10; second.id = 20;
    LLMeshSkinInfo left{1}, right{2}, alias{1};
    gPipeline.list = {&rows[0], &rows[1], &rows[2], &rows[3], &rows[4], &rows[5]};
    for (U32 i = 0; i < 6; ++i) {
        rows[i].mAvatar = i < 4 ? &first : &second;
        rows[i].mSkinInfo = i < 2 ? &left : &right;
    }
    for (auto draw : {LLRenderPass::pushRiggedGLTFBatches, LLRenderPass::pushUntexturedRiggedBatches}) {
        events = {}; draw(0);
        assert((events.batches == std::vector<U32>{2, 2, 2}));
        // Each upload and each issued draw record its pose.
        assert((events.palette == std::vector<U32>{11,11,11,12,12,12,22,22,22}));
        rows[1].mSkinInfo = &alias;
        events = {}; draw(0);
        assert((events.batches == std::vector<U32>{2, 2})); // same hash, different skin object
        rows[1].mSkinInfo = &left;
        first.cache.mMatrixPalette.clear();
        events = {}; draw(0);
        assert((events.issued == std::vector<U32>{12, 15}));
        first.cache.mMatrixPalette.push_back(1);
        rows[1].mSkinInfo = nullptr;
        events = {}; draw(0);
        assert((events.issued == std::vector<U32>{0, 6, 9, 12, 15}));
        rows[1].mSkinInfo = &left;
        llgeometry::enabled = false; events = {}; draw(0);
        assert(events.issued.size() == 6 && events.batches.empty());
        llgeometry::enabled = true;
    }
}
'''


def fixture():
    pool = (VIEWER / 'lldrawpool.cpp').read_text(encoding='utf-8-sig')

    def function(signature):
        begin = pool.index(signature)
        return pool[begin:pool.index('\n}', begin) + 2] + '\n'

    def header(file, namespace):
        text = (VIEWER / file).read_text(encoding='utf-8-sig')
        return text[text.index('namespace ' + namespace + '\n'):] + '\n'

    methods = ('static bool ownsWorldSurfaces(', 'static bool pbrImagesReady(', 'static bool samePbrInputs(',
               'static U32 drawGLTFBatch(', 'void LLRenderPass::pushGLTFBatches(U32 type)',
               'void LLRenderPass::pushGLTFBatch(', 'void LLRenderPass::pushRiggedGLTFBatch(',
               'void LLRenderPass::pushRiggedGLTFBatches(U32 type)', 'void LLRenderPass::pushUntexturedBatch(',
               'void LLRenderPass::pushUntexturedRiggedBatches(',
               'bool LLRenderPass::uploadMatrixPalette(LLVOAvatar* avatar, const LLMeshSkinInfo* skinInfo, '
               'const LLVOAvatar*& lastAvatar, U64& lastMeshId, bool& skipLastSkin)')
    return (STUBS + header('llsurfacebindings.h', 'llsurface') + header('llgeometrydraw.h', 'llgeometry')
            + ''.join(function(s) for s in methods) + CHECKS)


class PbrBatchTest(unittest.TestCase):
    def test_batch_boundaries_and_palettes(self):
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        with tempfile.TemporaryDirectory(dir=TEMP) as directory:
            path = Path(directory) / 'pbr.cpp'
            path.write_text(fixture(), encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', path, '-o', exe],
                           check=True, env=env, timeout=120)
            result = subprocess.run([exe], capture_output=True, text=True, timeout=30, env=env)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
