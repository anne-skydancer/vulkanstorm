// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

using F32 = float;
using U32 = std::uint32_t;
using U64 = std::uint64_t;
constexpr U32 LL_MAX_JOINTS_PER_MESH_OBJECT = 110;
U32 gFrameCount = 1;

struct LLPipeline
{
    static constexpr bool sImpostorRender = false, sShadowRender = false;
};

struct LLViewerTexture
{
    U32 id;
    int discard = 0;
    int getDiscardLevel() const { return discard; }
};

struct Image
{
    LLViewerTexture* texture = nullptr;
    LLViewerTexture* get() const { return texture; }
    LLViewerTexture* operator->() const { return texture; }
    operator LLViewerTexture*() const { return texture; }
    bool notNull() const { return texture != nullptr; }
};

struct LLViewerFetchedTexture
{
    inline static Image sWhiteImagep, sFlatNormalImagep;
};

struct LLGLTFMaterial
{
    enum { ALPHA_MODE_OPAQUE, ALPHA_MODE_BLEND, ALPHA_MODE_MASK };
    enum { GLTF_TEXTURE_INFO_BASE_COLOR, GLTF_TEXTURE_INFO_NORMAL, GLTF_TEXTURE_INFO_METALLIC_ROUGHNESS,
           GLTF_TEXTURE_INFO_EMISSIVE, GLTF_TEXTURE_INFO_COUNT };
    struct TextureTransform
    {
        using Pack = F32[8];
        Pack values{};
        void getPacked(Pack& output) const { std::copy_n(values, 8, output); }
    };
};

struct LLFetchedGLTFMaterial : LLGLTFMaterial
{
    Image mBaseColorTexture, mNormalTexture, mMetallicRoughnessTexture, mEmissiveTexture;
    TextureTransform mTextureTransform[GLTF_TEXTURE_INFO_COUNT];
    int mAlphaMode = ALPHA_MODE_OPAQUE;
    float mAlphaCutoff = .125f, mRoughnessFactor = .3f, mMetallicFactor = .4f;
    struct { F32 mV[3]; } mEmissiveColor{{.1f, .2f, .3f}};
    void bind(LLViewerTexture*);
};

struct LLMeshSkinInfo { U64 mHash; };
struct LLVOAvatar
{
    U32 mFrame = gFrameCount;
    std::vector<int> mMatrixPalette{1, 2};
    std::vector<F32> mGLMp = std::vector<F32>(24);
    const LLVOAvatar& updateSkinInfoMatrixPalette(const LLMeshSkinInfo*) const { return *this; }
};

struct LLShaderMgr
{
    enum { DIFFUSE_MAP, BUMP_MAP, SPECULAR_MAP, EMISSIVE_MAP,
           MINIMUM_ALPHA, TEXTURE_BASE_COLOR_TRANSFORM, ROUGHNESS_FACTOR, METALLIC_FACTOR,
           EMISSIVE_COLOR, TEXTURE_NORMAL_TRANSFORM, TEXTURE_METALLIC_ROUGHNESS_TRANSFORM,
           TEXTURE_EMISSIVE_TRANSFORM, AVATAR_MATRIX };
};

struct LLGLSLShader : LLShaderMgr
{
    inline static LLGLSLShader* sCurBoundShaderPtr;
    U32 mProgramObject = 1, samplerMask = 15, uploads = 0, transforms = 0;
    std::array<std::array<float, 8>, AVATAR_MATRIX> uniforms{};
    std::vector<U32> calls;
    std::vector<F32> palette;
    void bindTexture(U32 slot, LLViewerTexture* image)
    {
        calls.push_back(slot);
        if (samplerMask & (1u << slot))
        {
            assert(image);
            uniforms[slot][0] = float(image->id ? image->id : 99); // fallback
            if (!image->id) image->discard = 2; // immediate update visible to an aliased normal
        }
    }
    void uniform1f(U32 slot, float value)
    {
        calls.push_back(slot);
        uniforms[slot][0] = value;
    }
    void uniform3fv(U32 slot, U32 count, const float* values)
    {
        calls.push_back(slot);
        assert(count == 1);
        std::copy_n(values, 3, uniforms[slot].begin());
    }
    void uniform4fv(U32 slot, U32 count, const float* values)
    {
        calls.push_back(slot);
        assert(count == 2);
        ++transforms;
        std::copy_n(values, 8, uniforms[slot].begin());
    }
    void uniformMatrix3x4fv(U32 slot, U32 count, bool transpose, const float* values)
    {
        assert(slot == AVATAR_MATRIX && !transpose);
        ++uploads;
        palette.assign(values, values + 12 * count);
    }
};

#include "bindings.inc"

void compareMaterials()
{
    LLViewerTexture white{1}, flat{2}, base{3}, normal{4}, orm{5}, emission{6}, media{7};
    LLViewerFetchedTexture::sWhiteImagep = {&white};
    LLViewerFetchedTexture::sFlatNormalImagep = {&flat};
    LLFetchedGLTFMaterial mat;
    for (U32 i = 0; i < 4; ++i)
    {
        mat.mTextureTransform[i].values[0] = float(i + 1);
        mat.mTextureTransform[i].values[4] = float(i + 9);
    }
    U32 tested = 0;
    for (int mode = 0; mode < 3; ++mode)
    for (U32 flags = 0; flags < 128; ++flags)
    for (U32 channels = 0; channels < 16; ++channels)
    {
        mat.mAlphaMode = mode;
        mat.mBaseColorTexture = {flags & 1 ? &base : nullptr};
        mat.mNormalTexture = {flags & 2 ? &normal : nullptr};
        mat.mMetallicRoughnessTexture = {flags & 4 ? &orm : nullptr};
        mat.mEmissiveTexture = {flags & 8 ? &emission : nullptr};
        auto* override_image = flags & 16 ? &media : nullptr;
        normal.discard = flags & 32 ? 5 : 4;
        if (flags & 64) mat.mBaseColorTexture = {&normal};
        normal.id = flags & 64 ? 0 : 4;

        LLGLSLShader control, device;
        control.samplerMask = device.samplerMask = channels;
        LLGLSLShader::sCurBoundShaderPtr = &control;
        mat.bind(override_image);
        normal.discard = flags & 32 ? 5 : 4;
        llsurface::Bindings batch;
        batch.pbr(device, mat, override_image);
        assert(device.calls == control.calls && device.uniforms == control.uniforms);
        ++tested;
    }

    llsurface::Bindings batch;
    LLGLSLShader shader;
    batch.pbr(shader, mat, &media);
    media.id = 42; // streamed replacement must reach both channels
    batch.pbr(shader, mat, &media);
    assert(shader.transforms == 4 && shader.uniforms[LLShaderMgr::DIFFUSE_MAP][0] == 42 &&
           shader.uniforms[LLShaderMgr::EMISSIVE_MAP][0] == 42);
    mat.mTextureTransform[2].values[5] = .25f;
    batch.pbr(shader, mat, &media);
    assert(shader.transforms == 5 && shader.uniforms[LLShaderMgr::TEXTURE_METALLIC_ROUGHNESS_TRANSFORM][5] == .25f);
    ++shader.mProgramObject;
    batch.pbr(shader, mat, &media);
    assert(shader.transforms == 9);
    batch.invalidate();
    batch.pbr(shader, mat, &media);
    assert(shader.transforms == 13);
    std::cout << tested << " PBR comparisons, UV updates, media replacement and invalidation passed\n";
}

void checkPoses()
{
    llsurface::Bindings batch;
    LLGLSLShader a, b;
    b.mProgramObject = 2;
    LLVOAvatar avatar, other;
    avatar.mGLMp[23] = .75f;
    LLMeshSkinInfo skin{1}, attachment{2};
    assert(batch.skin(a, &avatar, &skin) && a.palette == avatar.mGLMp);
    assert(batch.skin(b, &avatar, &skin) && b.palette == avatar.mGLMp);
    assert(batch.skin(a, &avatar, &skin) && a.uploads == 1);
    assert(batch.skin(a, &avatar, &attachment) && a.uploads == 2);
    assert(batch.skin(a, &other, &attachment) && a.uploads == 3 && a.palette == other.mGLMp);
    ++gFrameCount;
    assert(!batch.skin(b, &avatar, &skin));
    avatar.mFrame = gFrameCount;
    avatar.mGLMp[0] = .625f;
    assert(batch.skin(b, &avatar, &skin) && b.uploads == 2 && b.palette == avatar.mGLMp);
    batch.invalidate();
    assert(batch.skin(b, &avatar, &skin) && b.uploads == 3);
    for (U32 id = 3; id <= 11; ++id)
    {
        a.mProgramObject = id;
        assert(batch.skin(a, &avatar, &skin));
    }
    assert(batch.skin(b, &avatar, &skin) && b.uploads == 4);
    assert(!batch.skin(a, nullptr, &skin) && !batch.skin(a, &avatar, nullptr));
    batch.invalidate();
    avatar.mGLMp.pop_back();
    assert(!batch.skin(a, &avatar, &skin));
    avatar.mGLMp.clear();
    avatar.mMatrixPalette.clear();
    assert(!batch.skin(a, &avatar, &skin));
    avatar.mMatrixPalette.resize(111);
    avatar.mGLMp.resize(111 * 12);
    assert(!batch.skin(a, &avatar, &skin));
    std::cout << "Packed pose changes, program switches, frame expiry, eviction and invalid ranges passed\n";
}

int main()
{
    compareMaterials();
    checkPoses();
}
