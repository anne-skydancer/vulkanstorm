// SPDX-License-Identifier: GPL-3.0-or-later
// Offline CPU harness. Nothing here links to the viewer or issues GL calls.
#include "llviewerprecompiledheaders.h"
#include "oracle.h"
#include <iostream>
#include <vector>

namespace mesh_vertex
{
// The extracted writer is compiled verbatim. Give it a complete rebuild of one
// static or bind-shaped face, already decoded including tangents. Selection,
// partial rebuilds and active drawable bump rotations are outside this fixture.
template<class T> struct Ref
{
    T* p;
    Ref(T* obj = nullptr) : p(obj) {}
    T* get() const { return p; }
    T* operator->() const { return p; }
    T& operator*() const { return *p; }
    bool notNull() const { return p != nullptr; }
    bool isNull() const { return !p; }
    static void swap(Ref&, Ref&) { throw 1; }
};

struct LLVolumeFace
{
    S32 mNumVertices, mNumIndices;
    LLVector4a *mPositions, *mNormals, *mTangents, *mWeights, *mCenter;
    LLVector2* mTexCoords;
    U16* mIndices;
    LLVector2 mTexCoordExtents[2]{};
};
struct LLVolume
{
    LLVolumeFace face;
    int getNumVolumeFaces() const { return 1; }
    const LLVolumeFace& getVolumeFace(int) const { return face; }
    void genTangents(int) const {} // source has already supplied these
};
struct LLMeshSkinInfo { LLMatrix4a mBindShapeMatrix; };

struct LLVertexBuffer
{
    enum { TYPE_NORMAL, TYPE_TANGENT, TYPE_WEIGHT4, TYPE_COLOR, TYPE_EMISSIVE,
           TYPE_TEXCOORD1, TYPE_TEXCOORD2 };
    const Face& f;
    std::vector<LLVector4a> pos, norm, tangent, weights;
    std::vector<LLVector2> uv0, uv1, uv2;
    std::vector<LLColor4U> color, glow;
    std::vector<U16> index;
    LLVertexBuffer(const Face& face, size_t n, size_t k)
      : f(face), pos(n), norm(n), tangent(n), weights(n), uv0(n), uv1(n), uv2(n),
        color(n), glow(n), index(k) {}
    bool hasDataType(int attr) const
    {
        switch (attr)
        {
        case TYPE_TEXCOORD1: return (f.flags & MATERIAL) || f.bump;
        case TYPE_TEXCOORD2: return f.flags & MATERIAL;
        case TYPE_WEIGHT4: return f.flags & RIGGED;
        default: return true;
        }
    }
    U32 getNumVerts() const { return U32(pos.size()); }
    S32 getNumIndices() const { return S32(index.size()); }
    const LLVertexBuffer& getTypeMask() const { throw 1; }
    void clone(LLVertexBuffer&) { throw 1; }
    void unmapBuffer() { throw 1; }

    void getVertexStrider(LLStrider<LLVector3>& s, int, int) { s = reinterpret_cast<LLVector3*>(pos.data()); }
    void getNormalStrider(LLStrider<LLVector3>& s, int, int) { s = reinterpret_cast<LLVector3*>(norm.data()); }
    void getTangentStrider(LLStrider<LLVector3>& s, int, int) { s = reinterpret_cast<LLVector3*>(tangent.data()); }
    void getWeight4Strider(LLStrider<LLVector4a>& s, int, int) { s = weights.data(); }
    void getTexCoord0Strider(LLStrider<LLVector2>& s, int, int) { s = uv0.data(); }
    void getTexCoord1Strider(LLStrider<LLVector2>& s, int, int) { s = uv1.data(); }
    void getTexCoord2Strider(LLStrider<LLVector2>& s, int, int) { s = uv2.data(); }
    void getColorStrider(LLStrider<LLColor4U>& s, int, int) { s = color.data(); }
    void getEmissiveStrider(LLStrider<LLColor4U>& s, int, int) { s = glow.data(); }
    void getIndexStrider(LLStrider<U16>& s, int, int) { s = index.data(); }
};

struct LLGLTFMaterial
{
    LLColor4 mBaseColor;
    enum TextureInfo { GLTF_TEXTURE_INFO_BASE_COLOR, GLTF_TEXTURE_INFO_METALLIC_ROUGHNESS,
                       GLTF_TEXTURE_INFO_NORMAL, GLTF_TEXTURE_INFO_EMISSIVE };
    struct Transform { int mScale, mOffset, mRotation; } mTextureTransform[4]{};
    static void convertPBRTransformToTexture(int, int, int, float&, float&, float&, float&, float&) { throw 1; }
};
struct LLMaterial
{
    const Face& f;
    struct Map { bool empty; bool isNull() const { return empty; } };
    Map getNormalID() const { return {false}; }
    Map getSpecularID() const { return {!(f.flags & SPECULAR)}; }
    static void pair(float& s, float& t, const float* src) { s=src[0]; t=src[1]; }
    void getNormalOffset(float& s, float& t) const { pair(s,t,f.transform[1].offset); }
    void getNormalRepeat(float& s, float& t) const { pair(s,t,f.transform[1].scale); }
    void getSpecularOffset(float& s, float& t) const { pair(s,t,f.transform[2].offset); }
    void getSpecularRepeat(float& s, float& t) const { pair(s,t,f.transform[2].scale); }
    float getNormalRotation() const { return f.transform[1].rotation; }
    float getSpecularRotation() const { return f.transform[2].rotation; }
};
struct LLTextureEntry
{
    const Face& f;
    LLMaterial* mat;
    LLGLTFMaterial* pbr;
    LLGLTFMaterial* getGLTFRenderMaterial() const { return pbr; }
    Ref<LLMaterial> getMaterialParams() const { return mat; }
    bool isSelected() const { return false; }
    enum { TEX_GEN_DEFAULT, TEX_GEN_PLANAR };
    U8 getTexGen() const { return f.flags & PLANAR ? TEX_GEN_PLANAR : TEX_GEN_DEFAULT; }
    U8 getBumpmap() const { return U8(f.bump); }
    U8 getShiny() const { return U8(f.shiny); }
    // Keep an unrelated TE colour under PBR so accidentally using it instead
    // of the GLTF material's base colour would fail the packed-byte check.
    LLColor4 getColor() const { return pbr ? LLColor4(0.f,1.f,0.f,.1f) : LLColor4(f.color); }
    float getGlow() const { return f.glow; }
    float getRotation() const { return f.transform[0].rotation; }
    float getScaleS() const { return f.transform[0].scale[0]; }
    float getScaleT() const { return f.transform[0].scale[1]; }
    void getScale(float* s, float* t) const { LLMaterial::pair(*s,*t,f.transform[0].scale); }
    void getOffset(float* s, float* t) const { LLMaterial::pair(*s,*t,f.transform[0].offset); }
};
struct Texture
{
    const Face& f;
    bool hasGLTexture() const { return f.width > 0; }
    S32 getWidth() const { return f.width; }
    S32 getHeight() const { return f.height; }
    S32 getDiscardLevel() const { return f.discard; }
};
struct LLVOVolume
{
    LLTextureEntry* te;
    LLVolume* volume;
    U8 mTexAnimMode;
    bool mTextureAnimp;
    LLTextureEntry* getTE(int) const { return te; }
    LLVolume* getVolume() const { return volume; }
    LLVector3 getScale() const { return LLVector3(te->f.scale); }
    bool isVolumeGlobal() const { return false; }
};
struct LLDrawable
{
    LLVOVolume* object;
    enum { REBUILD_VOLUME, REBUILD_POSITION, REBUILD_COLOR, REBUILD_TCOORD };
    LLVOVolume* getVOVolume() { return object; }
    bool isState(int) const { return false; }
    bool isStatic() const { return true; }
    bool isActive() const { return false; }
    LLMatrix4 getRenderMatrix() const { throw 1; }
};
struct LLPipeline
{
    enum { RENDER_DEBUG_OCTREE, sRenderHighlightTextureChannel=0 };
    bool hasRenderDebugMask(int) const { return false; }
};
struct LLRender { enum { DIFFUSE_MAP, BASECOLOR_MAP, METALLIC_ROUGHNESS_MAP, GLTF_NORMAL_MAP, EMISSIVE_MAP }; };
struct LLGLSLShader { enum { sIndexedTextureChannels=32 }; };
struct Sky
{
    LLVector3 mBumpSunDir, moon;
    const Sky& getMoon() const { return *this; }
    LLVector3 getDirection() const { return moon; }
};
constexpr LLPipeline gPipeline{};
constexpr bool gDebugGL=false;
enum { BE_NO_BUMP=0, BE_BRIGHTNESS=1, BE_DARKNESS=2, FACE_DO_NOT_BATCH_TEXTURES=255 };
constexpr float MIN_TEX_ANIM_SIZE=512.f;

struct LLFace
{
    const Face& f;
    S32 mGeomCount, mIndicesCount;
    Ref<LLVertexBuffer> mVertexBuffer;
    Ref<LLVOVolume> mVObjp;
    LLDrawable* mDrawablep;
    LLMeshSkinInfo* mSkinInfo;
    LLMatrix4* mTextureMatrix;
    Ref<Texture> mTexture[1];
    struct { Sky* mVOSkyp; } gSky;
    Ref<LLVertexBuffer> mVertexBufferGLTF{};
    LLVector2 mTexExtents[2]{};
    S32 mGeomIndex=0, mIndicesIndex=0, mPoolType=0;
    U32 mTextureIndex=f.textureIndex;
    enum { TEXTURE_ANIM=ANIMATED, GLOBAL=128 };
    bool verify() const { return true; }
    void updateRebuildFlags() { throw 1; }
    bool isState(int mask) const { return f.flags & mask; }
    void setState(int) {}
    void clearState(int) {}
    bool isInAlphaPool() const { return f.flags & ALPHA; }
    LLTextureEntry* getTextureEntry() const { return mVObjp->getTE(0); }
    float getVirtualSize() const { return 0.f; }
    bool getGeometryVolume(const LLVolume&, S32, const LLMatrix4&, const LLMatrix3&, U16, bool, bool, bool);
};

#undef llassert
#undef LL_PROFILE_ZONE_SCOPED_CATEGORY_FACE
#undef LL_PROFILE_ZONE_NAMED_CATEGORY_FACE
#undef LL_WARNS
#undef LL_ENDL
#define llassert(expr) do { if (!(expr)) throw 2; } while (false)
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_FACE
#define LL_PROFILE_ZONE_NAMED_CATEGORY_FACE(name)
#define LL_WARNS() std::cerr
#define LL_ENDL std::endl
#include "face.inc"

static LLMatrix3 normals(const Face& f)
{
    LLMatrix3 m;
    for (int c=0; c<3; ++c)
        std::memcpy(m.mMatrix[c], f.normal + c*4, 3*sizeof(float));
    return m;
}

static LLMatrix4a normalMatrix(const Face& f)
{
    LLMatrix4a m;
    if (f.flags & RIGGED)
    {
        const auto inverseTranspose = glm::transpose(glm::inverse(glm::make_mat4(f.position)));
        m.loadu(glm::value_ptr(inverseTranspose));
    }
    else m.loadu(normals(f));
    return m;
}

// CPU uniform values as assembled by LLRender::syncMatrices. Inverting just
// the upper 3x3 can change the last bits even for an affine view.
extern "C" int sync_matrices(const float* view, const float* projection, float* mvp, float* normal)
{
    if (!view || !projection || !mvp || !normal) return -1;
    const glm::mat4 modelview = glm::make_mat4(view);
    const glm::mat4 combined = glm::make_mat4(projection) * modelview;
    const glm::mat4 inverseTranspose = glm::transpose(glm::inverse(modelview));
    std::memcpy(mvp,glm::value_ptr(combined),16*sizeof(float));
    for (int c=0; c<3; ++c)
        std::memcpy(normal + 3*c,glm::value_ptr(inverseTranspose) + 4*c,3*sizeof(float));
    return 0;
}

// Model per-draw CPU preparation independently of the vertex writer. Never
// source these values from the expected vertex buffer.
static void prepare(const Face& f, Prepared& p)
{
    p = {};
    std::memcpy(p.normal, normalMatrix(f).getF32ptr(), sizeof p.normal);
    for (int i=0; i<3; ++i)
    {
        p.cosine[i] = cos(f.transform[i].rotation);
        p.sine[i] = sin(f.transform[i].rotation);
    }
    if (f.bump)
    {
        const float* light = f.sun[2] > 0.f ? f.sun : f.moon;
        const bool scaled = f.width && (f.bump == BE_BRIGHTNESS || f.bump == BE_DARKNESS);
        const float pixel = scaled ? 2.f/float(std::max(f.width,f.height) << f.discard) : 1.f/256.f;
        for (int i=0; i<3; ++i)
        {
            p.rayS[i] = (pixel * f.transform[0].scale[0]) * light[i];
            p.rayT[i] = (pixel * f.transform[0].scale[1]) * light[i];
        }
    }
    LLColor4U tint;
    tint = LLColor4(f.color);
    if (!(f.flags & (ALPHA | PBR)) && (f.flags & (MATERIAL | SPECULAR)) != (MATERIAL | SPECULAR))
        tint.mV[3] = U8(f.shiny * 255 / 4);
    p.color = tint.asRGBA();
    p.glow = U32(llclamp(int(255.f*f.glow), 0, 255)) << 24;
}

static bool valid(const Face& f)
{
    return f.shiny <= 3 && f.bump <= 31 && f.discard < 16 && f.width <= 16384 && f.height <= 16384
        && (f.textureIndex < 32 || f.textureIndex == 255)
        && !((f.flags & PBR) && ((f.flags & MATERIAL) || f.bump));
}

extern "C" int bind_shape(const Face* f, Vertex* v, uint32_t n)
{
    if (!f || !v || !(f->flags & RIGGED) || !n || n > 65535) return -1;
    const LLMatrix4a bind(f->position), inverseTranspose = normalMatrix(*f);
    for (U32 i=0; i<n; ++i)
    {
        LLVector4a p, result;
        p.load3(v[i].position);
        bind.affineTransform(p, result);
        std::memcpy(v[i].position, result.getF32ptr(), 3*sizeof(float));
        for (auto vec : {v[i].normal, v[i].tangent})
        {
            p.load3(vec);
            inverseTranspose.rotate(p, result);
            std::memcpy(vec, result.getF32ptr(), 3*sizeof(float));
        }
    }
    return 0;
}

// Legacy bump alone uses the CPU's approximate reciprocal square root. Derive
// the second channel from source data, without reading any reference output.
extern "C" int bump_uv(const Face* f, const Vertex* src, uint32_t n, float* uv)
{
    if (!f || !src || !uv || !n || n>65535 || !valid(*f) || !f->bump || (f->flags & (PBR|MATERIAL)))
        return -1;
    Prepared p;
    prepare(*f,p);
    const LLMatrix4a normalMatrix(p.normal);
    LLMatrix4 animation;
    std::memcpy(animation.mMatrix, f->animation, sizeof f->animation);
    LLVector4a s, t, scale;
    s.load3(p.rayS);
    t.load3(p.rayT);
    scale.load3(f->scale);
    const LLVector4a axis(-p.sine[0],p.cosine[0],0.f);
    for (U32 i=0; i<n; ++i)
    {
        LLVector4a normal, tangent, b, local, direction;
        normal.load3(src[i].normal);
        tangent.loadua(src[i].tangent);
        b.setCross3(normal,tangent);
        b.mul(src[i].tangent[3]);
        LLMatrix4a frame;
        frame.setRows(tangent,b,normal);
        frame.rotate(axis,local);
        normalMatrix.rotate(local,direction);
        direction.normalize3fast();

        // Channel 1 has no legacy colour transform. Planar mapping and
        // animation do apply, in that order, before the two bump offsets.
        LLVector3 base(src[i].uv[0][0], src[i].uv[0][1], 0.f);
        if (f->flags & PLANAR)
        {
            LLVector4a pos, u, v;
            pos.load3(src[i].position);
            pos.mul(scale);
            if (std::abs(normal[0]) >= .5f) u.set(0.f,normal[0]<0 ? -1.f : 1.f,0.f);
            else u.set(normal[1]>0 ? -1.f : 1.f,0.f,0.f);
            v.setCross3(u,normal);
            base.mV[0] = 1.f + (2.f*u.dot3(pos).getF32()-.5f);
            base.mV[1] = -(2.f*v.dot3(pos).getF32()-.5f);
        }
        if (f->flags & ANIMATED) base = base*animation;
        uv[2*i]   = base.mV[0] + s.dot3(tangent).getF32();
        uv[2*i+1] = base.mV[1] + t.dot3(direction).getF32();
    }
    return 0;
}

extern "C" int oracle(const Face* face, const Vertex* in, uint32_t n, const uint16_t* indices,
                      uint32_t k, uint16_t base, Vertex* out, uint16_t* outIndices, Prepared* prepared)
try
{
    if (!face || !in || !indices || !out || !outIndices || !prepared || !valid(*face)
        || !n || n>65535 || !k || k>INT_MAX) return -1;
    const Face& f=*face;
    // Both the paired UV operation and 7.2.5's four-at-a-time colour stores
    // can touch padding. Only the logical vertex count leaves the DLL.
    const U32 padded = (n+3u)&~3u;
    std::vector<LLVector4a> pos(padded), normal(padded), tangent(padded), weights(padded);
    std::vector<LLVector2> uv(padded);
    std::vector<U16> idx(indices, indices+k);
    for (U32 i=0; i<n; ++i)
    {
        pos[i].loadua(in[i].position);
        normal[i].loadua(in[i].normal);
        tangent[i].loadua(in[i].tangent);
        weights[i].loadua(in[i].weights);
        uv[i].setVec(in[i].uv[0][0],in[i].uv[0][1]);
    }
    LLVector4a center(0.f,0.f,0.f);
    LLVolume volume{{S32(n), S32(k), pos.data(), normal.data(), tangent.data(), weights.data(),
                     &center, uv.data(), idx.data()}};
    LLVertexBuffer vb(f, padded, k);
    LLMaterial mat{f};
    LLGLTFMaterial pbr{LLColor4(f.color)};
    LLTextureEntry te{f, f.flags & MATERIAL ? &mat : nullptr, f.flags & PBR ? &pbr : nullptr};
    const bool animated = (f.flags & ANIMATED) != 0;
    LLVOVolume object{&te, &volume, U8(animated), animated};
    LLDrawable drawable{&object};
    LLMeshSkinInfo skin{LLMatrix4a(f.position)};
    LLMatrix4 position, animation;
    std::memcpy(position.mMatrix, f.position, sizeof f.position);
    std::memcpy(animation.mMatrix, f.animation, sizeof f.animation);
    Texture texture{f};
    Sky sky{LLVector3(f.sun), LLVector3(f.moon)};
    LLFace reference{f, S32(padded), S32(k), &vb, &object, &drawable, &skin,
                     animated ? &animation : nullptr, {&texture}, {&sky}};
    if (!reference.getGeometryVolume(volume, 0, position, normals(f), base, true, false, false))
        return -2;
    for (U32 i=0; i<n; ++i)
    {
        Vertex& dst = out[i];
        dst = {};
        std::memcpy(dst.position, vb.pos[i].getF32ptr(), sizeof dst.position);
        std::memcpy(dst.normal, vb.norm[i].getF32ptr(), sizeof dst.normal);
        std::memcpy(dst.tangent, vb.tangent[i].getF32ptr(), sizeof dst.tangent);
        if (f.flags & RIGGED)
            std::memcpy(dst.weights, vb.weights[i].getF32ptr(), sizeof dst.weights);
        std::memcpy(dst.uv[0], vb.uv0[i].mV, sizeof dst.uv[0]);
        if ((f.flags & MATERIAL) || f.bump) std::memcpy(dst.uv[1], vb.uv1[i].mV, sizeof dst.uv[1]);
        if (f.flags & MATERIAL) std::memcpy(dst.uv[2], vb.uv2[i].mV, sizeof dst.uv[2]);
        dst.color = vb.color[i].asRGBA();
        dst.glow = vb.glow[i].asRGBA();
    }
    std::memcpy(outIndices,vb.index.data(),k*sizeof(U16));
    prepare(f,*prepared);
    return 0;
}
catch (int status) { return status; }
catch (...) { return -3; }
}
