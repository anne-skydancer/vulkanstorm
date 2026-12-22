# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the viewer's bucket growth and mixed buffer run selection in isolation."""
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


class MeshRuns(unittest.TestCase):
    def test_viewer_buckets_and_buffer_boundaries(self):
        cpp = (ROOT / 'indra/newview/llvovolume.cpp').read_text(encoding='utf-8-sig')
        buckets = cpp[cpp.index('static bool grow_volume_face_buckets'):
                      cpp.index('void LLVolumeGeometryManager::rebuildGeom(')]
        begin = cpp.index('const S32 texture_index_channels', cpp.index('U32 LLVolumeGeometryManager::genDrawInfo'))
        cut = cpp.index('//create vertex buffer', begin)
        source = PRELUDE + buckets + START + cpp[begin:cut] + FINISH
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        with tempfile.TemporaryDirectory(dir=TEMP) as folder:
            path = Path(folder) / 'mixed.cpp'
            path.write_text(source, encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', path, '-o', exe],
                           check=True, env=env, timeout=120)
            subprocess.run([exe], check=True, env=env, timeout=30)


if __name__ == '__main__':
    unittest.main()
