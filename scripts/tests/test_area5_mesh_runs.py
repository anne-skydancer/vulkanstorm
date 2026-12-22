# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the viewer's mixed draw runs, normal preparation and shader selection in isolation."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
TEMP = ROOT / '.fixture-tmp'

PRELUDE = r"""
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <vector>

using U8 = uint8_t;
using U32 = uint32_t;
using S32 = int32_t;
using LLMaterialID = int;
constexpr U32 MAX_FACE_COUNT = 4096;
constexpr U32 U32_MAX = UINT32_MAX;
constexpr U8 FACE_DO_NOT_BATCH_TEXTURES = 255;
static U32 sDynamicFaceBucketCap = MAX_FACE_COUNT;
#define LL_WARNS_ONCE(t) std::cerr
#define LL_ENDL std::endl
#define LL_PROFILE_ZONE_NAMED_CATEGORY_VOLUME(t)
template<int N> void* ll_aligned_malloc(size_t n) { return std::malloc(n); }
template<int N> void ll_aligned_free(void* p) { std::free(p); }

struct LLViewerTexture {} texture;
struct LLTextureEntry { int getMaterialID() const { return 1; } } entry;
struct LLFace {
    enum { RIGGED };
    bool skinned{}, ready{}, mAvatar{}, mSkinInfo{true};
    U32 order{};
    bool isState(int) const { return skinned; }
    void setDrawOrderIndex(U32 i) { order = i; }
    void setTextureIndex(U8) {}
    void setDrawInfo(void*) {}
    LLViewerTexture* getTexture() { return &texture; }
    LLTextureEntry* getTextureEntry() { return &entry; }
    U32 getIndicesCount() { return 60000; }
    U32 getGeomCount() { return 32768; }
};
bool can_batch_texture(LLFace*) { return true; }
namespace LLGLSLShader { constexpr S32 sIndexedTextureChannels = 4; }
namespace LLPipeline { constexpr bool sTextureBindTest = false; }
namespace llgeometry { bool meshRuntime() { return true; } }
namespace llmeshdraw {
bool companionsReady() { return true; }
bool canDrawFaceInAllPasses(const LLFace& f) { return f.ready; }
}
namespace llmeshscene { bool actorReadyForMeshStore(bool avatar) { return avatar; } }
"""

START = r"""
void verify(LLFace** faces, U32 count, bool rigged, bool batch_textures, bool distance_sort) {
    constexpr bool hud_group = false;
    constexpr U32 max_vertices = 65535;
    auto face_iter = faces;
    auto end_faces = faces + count;
    U32 residentRuns = 0, pending = 0, visited = 0;
"""

FINISH = r"""
        assert(i > face_iter && i <= end_faces);
        if (runOnMeshStore) ++residentRuns;
        else {
            assert(geom_count <= max_vertices && index_count == 60000 && i == face_iter + 1);
            ++pending;
        }
        while (face_iter != i) {
            auto* f = *face_iter++;
            assert(f->order == visited++);
            assert(runOnMeshStore == (f->ready && (!rigged || f->mAvatar)));
        }
    }
    assert(visited == count && pending == 3 && residentRuns == 3);
}
int main() {
    LLFace** lists[8][2]{};
    LLFace*** all[8]{};
    for (int i = 0; i < 8; ++i) {
        all[i] = lists[i];
        for (auto& list : lists[i]) list = static_cast<LLFace**>(std::calloc(MAX_FACE_COUNT, sizeof(LLFace*)));
    }
    constexpr U32 n = 8200;
    std::vector<LLFace> faces(2*n);
    U32 counts[2]{};
    for (U32 k = 0; k < n; ++k)
        for (U32 r = 0; r < 2; ++r) {
            auto& f = faces[2*k+r];
            f.skinned = r == 1;
            f.ready = k != 4095 && k != 4096 && (r || k != 8192);
            f.mAvatar = k != 8192;
            add_face(all[7], counts, &f, all);
        }
    for (U32 r = 0; r < 2; ++r) {
        assert(counts[r] == n);
        for (bool textures : {false,true})
            for (bool distance : {false,true})
                verify(all[7][r], counts[r], r, textures, distance);
    }
    for (auto& bucket : lists)
        for (auto* list : bucket) std::free(list);
}
"""


PREP = r"""
#include <cassert>
#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>
using F32 = float;
using S32 = int;
struct LLVector4a {
    float x,y,z;
    LLVector4a(float a, float b, float c):x(a),y(b),z(c) {}
    struct Scalar { float v; float getF32() const { return v; } };
    bool isFinite3() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
    Scalar dot3(const LLVector4a& b) const { return {x*b.x + y*b.y + z*b.z}; }
    void normalize3fast() {
        float s = 1.f / std::sqrt(dot3(*this).getF32());
        x *= s; y *= s; z *= s;
    }
};
struct LLVolumeFace { const LLVector4a* mNormals; const LLVector4a* mTangents; };
struct Program {
    std::string mName;
    struct Features { bool hasObjectSkinning{}, hasLighting{}, calculatesLighting{}, isAlphaLighting{}; } mFeatures;
    std::map<std::string,std::string> mDefines;
    std::vector<std::pair<std::string,int>> mShaderFiles{{"deferred/shadowSkinnedV.glsl",0}};
    int mShaderLevel{}, mShaderGroup{};
    bool mIsMeshStoreProgram{};
    void addPermutation(const char* key,const char* value) { mDefines[key] = value; }
};
@NORMAL@
int main() {
    // Prim sides accumulate triangle cross products. A raw |Nx| below 0.5
    // can still be the X face, and |Ny| can vary between triangle corners.
    const LLVector4a data[] = {{.125f,0,0},{0,6,0},{0,2,0},{0,0,0},{NAN,0,0}};
    LLVolumeFace vf{data,nullptr};
    assert(meshSourceNormal(vf,0).x == 1.f && data[0].x == .125f);
    assert(meshSourceNormal(vf,1).y == meshSourceNormal(vf,2).y);
    assert(meshSourceNormal(vf,3).isFinite3() && meshSourceNormal(vf,4).isFinite3());
    vf.mTangents = data;
    assert(meshSourceNormal(vf,0).x == data[0].x);
    for (bool pulledVariant : {false,true}) for (bool rigged : {false,true}) {
        Program base, out;
        base.mFeatures.hasObjectSkinning = rigged;
        // Dedicated shadow and occlusion programs carry no HAS_SKIN define.
        const char* meshVertexFile = "slang/mesh/meshSunShadowV.glsl";
        const std::vector<std::pair<const char*,const char*>> extraDefines;
        @COMPANION@
        (void)savedHasLighting;
        (void)savedCalcLighting;
        assert(!out.mFeatures.hasObjectSkinning);
        assert(out.mDefines.count("MESH_PULL") == pulledVariant);
        assert(out.mDefines.count("HAS_SKIN") == rigged);
    }
}
"""


BIND_SHAPE = r"""
#include <cmath>
#include <cassert>
#include <array>
#include <cstring>
#include <iostream>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
using F32 = float;
struct alignas(16) LLMatrix4a {
    float x[16];
    const float* getF32ptr() const { return x; }
    void loadu(const float* p) { std::memcpy(x, p, sizeof(x)); }
};
struct LLFace {
@FACE@
};
@REF@
@STORE@
int main() {
    LLFace::BindShapeNormals oracle;
    BindNormalsCache actual;
    int bad = 0, prior = 0;
    for(int k=0;k<2000;++k) {
        int i=(k%51)/2;
        glm::mat4 m(1.f);
        m[0][0]=.25f+float(i)/39.f; m[1][1]=1.25f+float(i)/23.f; m[2][2]=.57f;
        m[0][1]=i*.003f; m[2][1]=.0034f;
        m[3][0]=10.f-i; m[3][2]=3576.24f;
        LLMatrix4a shape;
        shape.loadu(glm::value_ptr(m));
        auto& ref=oracle.resolve(shape);
        auto& got=actual.resolve(shape);
        bad+=std::memcmp(ref.x,got.x,sizeof(ref.x))!=0;
        // The orthonormal-only inverse followed by transpose leaves the linear part unchanged.
        prior+=std::memcmp(ref.x,shape.x,3*sizeof(float))!=0;
    }
    std::cout << "Bind normal matrices checked 2000, different " << bad << ", prior shortcut different " << prior << "\n";
    return (bad || prior!=2000);
}
"""


class MeshRuns(unittest.TestCase):
    def test_bind_shape_normal_cache(self):
        # Exercise the actual #709 path and the store with identical GLM flags.
        dirs = [*ROOT.glob('build-*/packages/include'), Path('/usr/include'), Path('/usr/local/include')]
        include = next((p for p in dirs if (p / 'glm/glm.hpp').is_file()), None)
        if include is None:
            self.skipTest('GLM headers require a configured viewer build or a system install')
        src = ROOT / 'indra/newview'
        face = (src / 'llface.h').read_text(encoding='utf-8')
        legacy = (src / 'llface.cpp').read_text(encoding='utf-8')
        scene = (src / 'llmeshscene.cpp').read_text(encoding='utf-8')
        start = face.index('    class BindShapeNormals')
        definition = face[start:face.index('    bool getGeometryVolume(', start)]
        ref = legacy[legacy.index('const LLMatrix4a& LLFace::BindShapeNormals::resolve'):
                     legacy.index('bool LLFace::getGeometryVolume(')]
        store = scene[scene.index('struct BindNormalsCache'):scene.index('struct BumpRefreshSignature')]
        source = BIND_SHAPE.replace('@FACE@', definition).replace('@REF@', ref).replace('@STORE@', store)
        self.compile_and_run(source, ['-isystem', include])

    def test_normal_and_skinned_shadow_preparation(self):
        scene = (ROOT / 'indra/newview/llmeshscene.cpp').read_text(encoding='utf-8')
        draw = (ROOT / 'indra/newview/llmeshdraw.cpp').read_text(encoding='utf-8')
        normal = scene.index('static LLVector4a meshSourceNormal(')
        normal_fn = scene[normal:scene.index('\n    }', normal) + 6]
        start = draw.index('out.mName =', draw.index('bool buildOneCompanion('))
        setup = draw[start:draw.index('if (!out.createShader()', start)]
        self.compile_and_run(PREP.replace('@NORMAL@', normal_fn).replace('@COMPANION@', setup))

    def test_viewer_buckets_and_buffer_boundaries(self):
        cpp = (ROOT / 'indra/newview/llvovolume.cpp').read_text(encoding='utf-8-sig')
        buckets = cpp[cpp.index('static bool grow_volume_face_buckets'):
                      cpp.index('void LLVolumeGeometryManager::rebuildGeom(')]
        begin = cpp.index('const S32 texture_index_channels', cpp.index('U32 LLVolumeGeometryManager::genDrawInfo'))
        cut = cpp.index('//create vertex buffer', begin)
        source = PRELUDE + buckets + START + cpp[begin:cut] + FINISH
        self.compile_and_run(source)

    def compile_and_run(self, source, flags=()):
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        with tempfile.TemporaryDirectory(dir=TEMP) as folder:
            path = Path(folder) / 'mixed.cpp'
            path.write_text(source, encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', *flags, path, '-o', exe],
                           check=True, env=env, timeout=120)
            subprocess.run([exe], check=True, env=env, timeout=30)


if __name__ == '__main__':
    unittest.main()
