// SPDX-License-Identifier: GPL-3.0-or-later
// Supply just the viewer services used by the extracted production code.
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <limits>
#include <unordered_map>
#include <vector>

using U32 = std::uint32_t;
using S32 = std::int32_t;
using F32 = float;
using GLfloat = float;
constexpr auto S32_MAX = INT32_MAX;

struct LLVector4a
{
    float v[3]{};
    LLVector4a() = default;
    explicit LLVector4a(float a) : v{a, a, a} {}
    void set(float a, float b, float c) { v[0] = a; v[1] = b; v[2] = c; }
    void clear() { set(0, 0, 0); }
    float* getF32ptr() { return v; }
    const float* getF32ptr() const { return v; }
    float getF32() const { return v[0]; }
    LLVector4a dot3(const LLVector4a& b) const { return LLVector4a(v[0]*b.v[0] + v[1]*b.v[1] + v[2]*b.v[2]); }
    void setCross3(const LLVector4a& a, const LLVector4a& b)
    {
        set(a.v[1]*b.v[2] - a.v[2]*b.v[1], a.v[2]*b.v[0] - a.v[0]*b.v[2], a.v[0]*b.v[1] - a.v[1]*b.v[0]);
    }
    void div(const LLVector4a& b) { for (int i = 0; i < 3; ++i) v[i] /= b.v[i]; }
    void normalize3()
    {
        const auto length = dot3(*this).getF32();
        assert(std::isnormal(length));
        div(LLVector4a(std::sqrt(length)));
    }
};
#include "tangent.inc"

struct Texture { U32 name; U32 getTexName() const { return name; } };
struct Matrix { float mMatrix[16]; };
template<class T> struct Ref
{
    T* p{};
    Ref(T* v = nullptr) : p(v) {}
    T* get() const { return p; }
    T* operator->() const { return p; }
    operator T*() const { return p; }
    bool notNull() const { return p != nullptr; }
};
struct Source { U32 vertices{5}, indices{6}, type{1}, stride{2}; };
static std::vector<U32> issued;
struct Buffer
{
    bool pooled{true};
    U32 mask{3};
    Source source{};
    bool volume() const { return pooled; }
    U32 getNumVerts() const { return 64; }
    U32 getNumIndices() const { return 512; }
    U32 getTypeMask() const { return mask; }
    Source elementSource() const { return source; }
    void setBuffer() {}
    void drawRange(int, U32, U32, U32, U32 offset) { issued.push_back(offset); }
};
struct LLDrawInfo
{
    Ref<Buffer> mVertexBuffer;
    U32 mStart{}, mEnd{2}, mCount{3}, mOffset{};
    bool mAvatar{}, mSkinInfo{}, mMaterial{}, mGLTFMaterial{};
    Matrix* mModelMatrix{};
    Matrix* mTextureMatrix{};
    Ref<Texture> mTexture;
    std::vector<Ref<Texture>> mTextureList;
    float mAlphaMaskCutoff{.5f};
};
namespace LLCullResult { using drawinfo_iterator = LLDrawInfo**; }
namespace LLRenderPass
{
void applyModelMatrix(LLDrawInfo&) {}
void pushUntexturedBatch(LLDrawInfo& d) { issued.push_back(d.mOffset); }
void pushSunBatches(const U32*, U32);
}
namespace LLRender { enum { TRIANGLES, MM_TEXTURE, MM_TEXTURE0, MM_MODELVIEW }; }
namespace LLTexUnit { enum { TT_TEXTURE }; }
struct
{
    auto getTexUnit(U32) { return this; }
    void activate() {}
    void bindFast(Texture*) {}
    void unbindFast(int) {}
    void matrixMode(int) {}
    void loadMatrix(float*) {}
    void loadIdentity() {}
} gGL;
struct
{
    U32 mTextureMatrixOps{};
    std::vector<LLDrawInfo*> maps[3];
    LLDrawInfo** beginRenderMap(U32 i) { return maps[i].data(); }
    LLDrawInfo** endRenderMap(U32 i) { return maps[i].data() + maps[i].size(); }
} gPipeline;
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL
#define llassert assert
#define LL_WARNS() std::cerr
#define LL_ENDL std::endl
namespace llgeometry
{
struct Draw { Buffer* buffer; U32 start, end, count, offset; };
bool device = true, decline = false;
U32 batches = 0;
bool inGBuffer() { return device; }
bool submit(const Draw& d) { issued.push_back(d.offset); return true; }
bool submitBatch(const Draw* draws, U32 count)
{
    ++batches;
    if (decline) return false;
    for (U32 i = 0; i < count; ++i) submit(draws[i]);
    return true;
}
}
#include "draw.inc"
#include "sun.inc"

using GLint = std::int32_t;
namespace LLShaderMgr { constexpr U32 ALPHA_ST_SEED = 4; }
struct LLGLSLShader
{
    GLint location = 7;
    std::unordered_map<GLint, float> mValue;
    GLint getUniformLocation(U32 slot) { assert(slot == LLShaderMgr::ALPHA_ST_SEED); return location; }
};
static std::vector<U32> seeds;
void glUniform1i(GLint location, GLint seed) { assert(location == 7); seeds.push_back(U32(seed)); }
#include "seed.inc"

namespace LLViewerCamera { constexpr U32 CAMERA_SUN_SHADOW0 = 5; U32 sCurCameraID{}; }
namespace LLShadowMethod { constexpr U32 STOCHASTIC = 2; }
namespace llgeometry { bool canSubmitSun(U32 target) { return device && target != 0; } }

static void checkSun()
{
    constexpr U32 types[] = {0, 1, 2};
    struct Pool
    {
        U32 calls{};
        void pushSunBatches(const U32* passes, U32 count)
        {
            ++calls;
            LLRenderPass::pushSunBatches(passes, count);
        }
    } pool;
    auto* mSimplePool = &pool;
    struct Targets { U32 shadow[4]{1, 2, 3, 4}; } mMainRT, aux;
    auto* mRT = &mMainRT;
    constexpr U32 LOCAL_SHADOW_NONE = 0;
    U32 sLocalShadowPass = LOCAL_SHADOW_NONE, RenderShadowMethod = LLShadowMethod::STOCHASTIC;
    bool gCubeSnapshot = false, gSnapshot = false, depth_clamp = true, rigged = false;
    float gGLModelView[16]{};
    float* gGLLastMatrix = gGLModelView;
    auto route = [&](bool sun)
    {
        pool.calls = llgeometry::batches = 0;
        issued.clear();
        gGLLastMatrix = gGLModelView;
        U32 legacy = 0;
        auto renderObjects = [&](U32 pass, bool texture, bool batch, bool skin)
        {
            assert(pass == legacy && !texture && !batch && skin == rigged);
            ++legacy;
        };
        #include "sun_scope.inc"
        assert(pool.calls == U32(sun) && legacy == (sun ? 0u : 3u));
        assert(gGLLastMatrix == (sun ? nullptr : gGLModelView));
    };

    Buffer a,b;
    LLDrawInfo first, last;
    first.mVertexBuffer = &a;
    last.mVertexBuffer = &b;
    last.mOffset = 12;
    gPipeline.maps[0] = {&first};
    gPipeline.maps[2] = {&last};
    for (U32 camera = 4; camera <= 9; ++camera)
    {
        LLViewerCamera::sCurCameraID = camera;
        route(camera >= 5 && camera <= 8);
    }
    LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_SUN_SHADOW0;
    for (auto flag : {&gCubeSnapshot, &gSnapshot, &rigged, &depth_clamp, &llgeometry::device})
    {
        *flag = !*flag;
        route(false);
        *flag = !*flag;
    }
    mRT = &aux; route(false); mRT = &mMainRT;
    mMainRT.shadow[0] = 0; route(false); mMainRT.shadow[0] = 1;
    sLocalShadowPass = 1; route(false); sLocalShadowPass = 2; route(false); sLocalShadowPass = 0;
    RenderShadowMethod = 0; route(false); RenderShadowMethod = LLShadowMethod::STOCHASTIC;
    auto pair = [&](U32 batches)
    {
        route(true);
        assert(llgeometry::batches == batches && (issued == std::vector<U32>{0,12}));
    };
    pair(1);
    llgeometry::decline = true; pair(1); llgeometry::decline = false;
    Matrix model{};
    last.mModelMatrix = &model; pair(0); last.mModelMatrix = nullptr;
    last.mAvatar = true; pair(0); last.mAvatar = false;
    last.mSkinInfo = true; pair(0); last.mSkinInfo = false;
    b.pooled = false; pair(0); b.pooled = true;
    ++b.source.indices; pair(0); --b.source.indices;
    LLDrawInfo invalid = last;
    invalid.mOffset = 511;
    gPipeline.maps[1] = {nullptr, &invalid, &first};
    route(true);
    assert((issued == std::vector<U32>{0, 0, 12}));

    std::vector<LLDrawInfo> draws(129, first);
    for (auto& map : gPipeline.maps) map.clear();
    for (U32 i = 0; i < draws.size(); ++i)
    {
        draws[i].mOffset = i * 3;
        gPipeline.maps[i / 43].push_back(&draws[i]);
    }
    route(true);
    assert(issued.size() == draws.size() && llgeometry::batches == 2);
    for (U32 i = 0; i < issued.size(); ++i) assert(issued[i] == 3*i);
    std::cout << "Directional solid routing, ordered cross-list runs and fallback passed\n";
}

static void checkSeeds()
{
    LLGLSLShader shader;
    const std::vector<U32> values{0x1000000, 0x1000001, 0x7fffffffu, 0x80000000u, 0xffffffffu};
    shader.mValue[2] = .25f;
    for (auto value : values)
    {
        shader.mValue[7] = float(GLint(value));
        setCoverageSeed(shader, value);
        assert(shader.mValue.count(7) == 0 && shader.mValue.at(2) == .25f);
    }
    shader.location = -1;
    setCoverageSeed(shader, 123);
    assert(seeds == values);
    std::cout << "Exact 32-bit stochastic depth seeds passed\n";
}

int main()
{
    LLVector4a t, n;
    n.set(0, 0, 1);
    for (float x : {0.f, 1e-22f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
    {
        t.set(x, 0, 0);
        normalizeMeshTangent(t, n);
        assert(t.v[0] == 0 && t.v[1] == -1 && t.v[2] == 0);
    }
    n.clear();
    t.clear();
    normalizeMeshTangent(t, n);
    assert(t.v[0] == 1 && t.v[1] == 0 && t.v[2] == 0);
    t.set(0, 0, 3);
    normalizeMeshTangent(t, n);
    assert(t.v[0] == 0 && t.v[1] == 0 && t.v[2] == 1);

    Texture first{1}, other{2};
    Matrix animated{};
    Buffer a, b;
    LLDrawInfo head;
    head.mVertexBuffer = &a;
    head.mTexture = &first;
    LLDrawInfo next = head;
    next.mVertexBuffer = &b;
    next.mOffset = 3;
    LLDrawInfo* pair[]{&head, &next};
    auto issue = [&](U32 count)
    {
        issued.clear();
        llgeometry::batches = 0;
        assert(pushTexturedRange(head, true, true, pair, pair + 2) == count);
        assert(llgeometry::batches == count - 1);
        assert(issued.size() == count && issued.front() == 0 && issued.back() == 3*(count-1));
    };
    issue(2);
    llgeometry::decline = true;
    issue(2);
    llgeometry::decline = false;
    llgeometry::device = false;
    issue(1);
    llgeometry::device = true;
    next.mTexture = &other; issue(1);
    next.mTexture = &first;
    first.name = 0; issue(1);
    first.name = 1;
    next.mAlphaMaskCutoff = .25f; issue(1);
    next.mAlphaMaskCutoff = .5f;
    for (auto flag : {&next.mAvatar, &next.mSkinInfo, &next.mMaterial, &next.mGLTFMaterial,
                      &head.mAvatar, &head.mSkinInfo, &head.mMaterial, &head.mGLTFMaterial})
    {
        *flag = true; issue(1); *flag = false;
    }
    next.mModelMatrix = &animated; issue(1);
    next.mModelMatrix = nullptr;
    next.mTextureMatrix = &animated; issue(1);
    head.mTextureMatrix = &animated; issue(1);
    assert(gPipeline.mTextureMatrixOps == 1);
    next.mTextureMatrix = head.mTextureMatrix = nullptr;
    b.pooled = false; issue(1);
    b.pooled = true;
    ++b.source.vertices; issue(1); --b.source.vertices;
    ++b.source.indices; issue(1); --b.source.indices;
    ++b.mask; issue(1); --b.mask;
    next.mOffset = 511; issue(1);
    next.mOffset = 3;
    head.mTextureList = {&first, &other}; issue(1);
    next.mTextureList = {&other, &first}; issue(1);
    next.mTextureList = head.mTextureList; issue(2);
    next.mTextureList[1] = head.mTextureList[1] = nullptr; issue(1);
    // Split a long compatible run, preserve each local index once, and
    // restore scalar submission for the final isolated command.
    head.mTextureList.clear();
    std::vector<LLDrawInfo> draws(129, head);
    std::vector<LLDrawInfo*> entries;
    for (U32 i = 0; i < draws.size(); ++i)
    {
        draws[i].mOffset = i*3;
        entries.push_back(&draws[i]);
    }
    issued.clear();
    llgeometry::batches = 0;
    auto* p = entries.data();
    auto* end = p + entries.size();
    while (p != end) p += pushTexturedRange(**p, true, true, p, end);
    assert(llgeometry::batches == 2 && issued.size() == entries.size());
    for (U32 i = 0; i < issued.size(); ++i) assert(issued[i] == 3*i);
    std::cout << "Tangent repair and textured batch boundaries passed\n";
    checkSun();
    checkSeeds();
}
