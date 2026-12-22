# SPDX-License-Identifier: GPL-3.0-or-later
"""Use the live motion registry, submission and frame lifecycle with a recording GL stub."""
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
#include "llstochasticmotion.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <type_traits>
#include <vector>
using U8 = std::uint8_t;
using U32 = std::uint32_t;
using U64 = std::uint64_t;
using F32 = float;
using GLuint = U32;
using GLsizei = int;
using GLint = int;
constexpr U32 LL_MAX_JOINTS_PER_MESH_OBJECT = 110;
U32 gFrameCount = 1;
enum { GL_FALSE, GL_DEPTH_COMPONENT24, GL_R32F, GL_R32UI, GL_RED_INTEGER, GL_DEPTH_COMPONENT,
       GL_UNSIGNED_INT, GL_READ_WRITE, GL_READ_ONLY, GL_TEXTURE_2D, GL_SHADER_IMAGE_ACCESS_BARRIER_BIT,
       GL_TEXTURE_UPDATE_BARRIER_BIT };
#define LL_INFOS(x) std::cout
#define LL_ENDL std::endl
namespace LLShaderMgr { enum { DEFERRED_DEPTH, SCENE_DEPTH }; }
struct { int mGLMaxTextureSize = 16384; } gGLManager;
namespace llgeometry { bool enabled = true; bool active() { return enabled; } }
namespace LLStochasticEngine {
    U32 alive = 0, capacity = 5;
    U32 newTexture2D(int, U32 w, U32 h, int, void*, int, int) {
        assert(w > 0 && h > 0);
        return alive < capacity ? ++alive : 0;
    }
    void deleteTexture(U32& name) { if (name) --alive; name = 0; }
}
namespace glm {
    using mat4 = std::array<F32, 16>;
    const F32* value_ptr(const mat4& value) { return value.data(); }
}
struct {
    glm::mat4 mv{}, proj{};
    const auto& getModelviewMatrix() const { return mv; }
    const auto& getProjectionMatrix() const { return proj; }
} gGL;
U32 key, copies, bound;
int valid;
F32 matrix, palette;
void glClearTexImage(U32 image, int, int, int, const U32* data) { assert(image && *data == ~0u); }
void glBindImageTexture(U32 slot, U32 image, int, int, int, int, int) {
    if (image) bound |= 1u << slot;
    else bound &= ~(1u << slot);
}
void glMemoryBarrier(int) {}
void glCopyImageSubData(U32 src, int, int, int, int, int, U32 dst, int, int, int, int, int, U32 w, U32 h, int) {
    assert(src && dst && src != dst && w == 640 && h == 480);
    ++copies;
}
void glUniformMatrix4fv(int location, int, int, const F32* value) { if (location == 1) matrix = *value; }
void glUniformMatrix3x4fv(int, int n, int, const F32* value) { assert(n == 2); palette = *value; }
void glUniform1ui(int, U32 value) { key = value; }
void glUniform1i(int, int value) { valid = value; }
void glUniform2f(int, F32 width, F32 height) { assert(width == 640 && height == 480); }

template<class T> class LLPointer {
    T* p;
public:
    LLPointer(T* ptr = nullptr) : p(ptr) {}
    T* get() const { return p; }
    operator T*() const { return p; }
    const T& operator*() const { return *p; }
    const T* operator->() const { return p; }
};
struct LLUUID {
    U64 mData = 0;
    static const LLUUID null;
    U64 getDigest64() const { return mData; }
    bool isNull() const { return !mData; }
    bool operator==(LLUUID rhs) const { return mData == rhs.mData; }
    bool operator!=(LLUUID rhs) const { return !(*this == rhs); }
};
const LLUUID LLUUID::null;
struct Skin { LLUUID mMeshID{11}; U64 mHash = 12; };
struct Avatar {
    LLUUID id{13};
    struct {
        U32 mFrame = 1;
        std::vector<int> mMatrixPalette{0, 1};
        std::vector<float> mGLMp = std::vector<float>(24);
    } pose;
    const LLUUID& getID() const { return id; }
    const auto& updateSkinInfoMatrixPalette(const Skin*) { return pose; }
};
struct LLViewerTexture {
    enum { FETCHED_TEXTURE, LOD_TEXTURE };
    U32 name = 10;
    bool media = false;
    LLUUID id{4};
    int getType() const { return FETCHED_TEXTURE; }
    const LLUUID& getID() const { return id; }
    bool hasParcelMedia() const { return media; }
    const LLViewerTexture* getGLTexture() const { return this; }
    U32 getTexName() const { return name; }
    int getDiscardLevel() const { return 0; }
    int getAddressMode() const { return 0; }
};
struct Mat {
    bool mDoubleSided = false;
    F32 roughness = .5f;
    LLPointer<LLViewerTexture> mNormalTexture, mMetallicRoughnessTexture;
};
namespace llsurface {
struct Pbr {
    F32 cutoff{}, metallic{}, roughness, emissive{}, transforms{};
    LLViewerTexture *base, *emission{};
    Pbr(const Mat& mat, LLViewerTexture* tex) : roughness(mat.roughness), base(tex) {}
};
}
struct Buffer { U64 revision = 1; U64 publishedRevision() const { return revision; } };
class LLDrawInfo {
public:
    struct Binding {
        bool valid{};
        U64 revision = 100;
        struct { U32 vertex = 15, vertices = 3, index = 27; } slice;
        U64 motionRevisionKey() const { return revision; }
    } mMeshBinding;
    LLPointer<Buffer> mVertexBuffer;
    U32 mStart{}, mEnd = 2, mCount = 3, mOffset{};
    LLPointer<Avatar> mAvatar;
    LLPointer<Skin> mSkinInfo;
    LLPointer<int> mMaterial;
    LLPointer<Mat> mGLTFMaterial;
    LLPointer<LLViewerTexture> mTexture, mNormalMap, mSpecularMap;
    std::vector<LLPointer<LLViewerTexture>> mTextureList;
    LLUUID mMaterialID;
    U32 mFaceTextureUnits{}, mShaderMask{}, mStochasticRank{}, mStochasticSeed{}, mDiffuseAlphaMode{};
    bool mFullbright{};
    F32 mEnvIntensity{}, mAlphaMaskCutoff{};
    struct { F32 mV[4]{}; } mSpecColor;
};
class LLStochasticHistory {
public:
    bool used = true;
    bool historyUsed() const { return used; }
    bool temporal() const { return true; }
    bool matches(U32 w, U32 h) const { return w == 640 && h == 480; }
};
class LLGLSLShader {
public:
    U32 mProgramObject = 1;
    void unbindTexture(int) {}
} base;
struct Opacity {
    LLGLSLShader* original = &base;
    LLGLSLShader shader;
    int modelView = 1, projection = 2, palette = 3, valid = 4, key = 5, size = 6;
    U32 uploaded = 0;
};
struct LLStochasticMotion::Programs { Opacity opacity[1]; LLGLSLShader blend; };
void LLStochasticMotion::loadShaders() { mPrograms.reset(new Programs); }
'''

CHECKS = r'''
int main() {
    LLStochasticMotion motion;
    LLStochasticHistory history;
    motion.loadShaders();
    for (U32 w : {0u, 16385u, 8192u}) {
        motion.allocate(w, w == 8192 ? 4096 : 1);
        assert(!LLStochasticEngine::alive);
    }
    motion.allocate(640, 0);
    assert(!LLStochasticEngine::alive);
    for (U32 i = 0; i < 5; ++i) {
        LLStochasticEngine::capacity = i;
        motion.allocate(640, 480);
        assert(!LLStochasticEngine::alive);
    }
    LLStochasticEngine::capacity = 5;
    motion.allocate(640, 480);
    assert(LLStochasticEngine::alive == 5);
    LLViewerTexture image;
    Buffer a, b;
    LLDrawInfo head;
    head.mVertexBuffer = &a;
    head.mTexture = &image;
    LLDrawInfo tail = head;
    tail.mVertexBuffer = &b;
    LLPointer<LLDrawInfo> draws[]{&head, &tail};
    auto issue = [&](bool verified = true, U32 count = 2) {
        auto* shader = motion.opacity(&base);
        assert(shader != &base);
        valid = -1;
        motion.submit(*shader, draws, count, verified);
        assert(valid >= 0);
    };
    auto finish = [&]() {
        motion.endOpacity();
        assert(!bound && !motion.collecting());
        motion.endFrame(motion.resolve(base), 10);
    };
    auto display = [&]() {
        motion.begin(history, true);
        assert(motion.collecting() && bound == 14u);
        issue();
        finish();
    };
    gGL.mv[0] = 4;
    display();
    assert(!valid && key && copies == 1);
    gGL.mv[0] = 9;
    display();
    assert(valid == 1 && matrix == 4);
    auto changed = [&]() {
        display(); assert(key && !valid);
        display(); assert(key && valid);
    };
    ++b.revision; changed();
    ++tail.mOffset; changed();
    tail.mMeshBinding.valid = true;
    tail.mVertexBuffer = nullptr;
    changed();
    ++tail.mMeshBinding.slice.index; changed();
    ++tail.mMeshBinding.slice.vertex; changed();
    ++tail.mMeshBinding.revision; changed();
    tail.mMeshBinding.valid = false;
    tail.mVertexBuffer = &b;
    changed();
    ++tail.mStochasticSeed; changed();
    ++image.id.mData; changed();
    ++image.name; changed();
    Mat mat;
    head.mGLTFMaterial = &mat; changed();
    mat.roughness = .875f; changed();
    image.media = true; display(); assert(!key && !valid);
    image.media = false; changed();
    history.used = false; display(); assert(key && !valid);
    history.used = true; display(); assert(valid);
    motion.begin(history, false);
    assert(!motion.collecting() && &motion.resolve(base) == &base);
    changed();
    LLGLSLShader missing;
    motion.begin(history, true);
    assert(motion.opacity(&missing) == &missing && &motion.resolve(base) == &base);
    finish();
    changed();
    Avatar avatar;
    Skin skin;
    head.mAvatar = &avatar;
    head.mSkinInfo = &skin;
    avatar.pose.mGLMp[0] = 12;
    display(); assert(key && !valid);
    avatar.pose.mGLMp[0] = 19;
    display(); assert(key && valid == 2 && palette == 12);
    ++gFrameCount;
    display(); assert(!key && !valid);
    avatar.pose.mFrame = gFrameCount;
    changed();
    ++skin.mMeshID.mData; changed();
    avatar.pose.mGLMp[23] = NAN; display(); assert(!key && !valid);
    avatar.pose.mGLMp[23] = 0; changed();
    motion.begin(history, true);
    for (U32 i = 0; i < RUN_LIMIT; ++i) {
        issue();
        assert((key & 0xfffffu) == 1u << i);
    }
    issue(); assert(!key && !valid);
    issue(false); assert(!key && !valid);
    issue(true, 33); assert(!key && !valid);
    finish();
    auto frame = std::make_unique<Frame>();
    frame->reset();
    for (U32 i = 0; i < 8; ++i) {
        avatar.id.mData += SLOT_COUNT;
        assert(frame->group(head) < SLOT_COUNT);
    }
    avatar.id.mData += SLOT_COUNT;
    assert(frame->group(head) == SLOT_COUNT);
    frame->reset();
    frame->floats = MAX_PALETTE_FLOATS - 23;
    assert(frame->group(head) == SLOT_COUNT);
    frame->bytes = MAX_RECORD_BYTES - 1;
    Run run{};
    assert(!frame->record(run, draws, 2, 1) && run.size == 0);
    motion.release();
    assert(!LLStochasticEngine::alive);
}
'''


class MotionRegistryTest(unittest.TestCase):
    def test_motion(self):
        body = (VIEWER / 'llstochasticmotion.cpp').read_text(encoding='utf-8')

        def part(first, after):
            start = body.index(first)
            return body[start:body.index(after, start)]

        source = (STUBS + part('// A frame stores only values.', '\n}\n\nstruct LLStochasticMotion::Programs') +
                  part('struct LLStochasticMotion::Targets', 'void LLStochasticMotion::loadShaders') +
                  part('void LLStochasticMotion::allocate', 'void LLStochasticMotion::bindHistory') +
                  part('void LLStochasticMotion::endFrame', '#else') +
                  body[body.index('LLStochasticMotion::LLStochasticMotion()'):] + CHECKS)
        compiler = shutil.which('clang++') or shutil.which('g++')
        self.assertIsNotNone(compiler)
        TEMP.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(TEMP), TMP=str(TEMP), TMPDIR=str(TEMP))
        with tempfile.TemporaryDirectory(dir=TEMP) as directory:
            path = Path(directory) / 'motion.cpp'
            path.write_text(source, encoding='utf-8')
            exe = path.with_suffix('.exe')
            subprocess.run([compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', VIEWER,
                            path, '-o', exe], check=True, env=env, timeout=120)
            result = subprocess.run([exe], capture_output=True, text=True, timeout=30, env=env)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
