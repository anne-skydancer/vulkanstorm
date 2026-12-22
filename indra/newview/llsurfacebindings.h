// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llfetchedgltfmaterial.h"
#include "llgeometryplatform.h"
#include "llglslshader.h"
#include "lljoint.h"
#include "llshadermgr.h"
#include "llvoavatar.h"
#if LL_HAS_GL46_DEVICE
#include "llpalettebinding.h"
#endif
#include <cstring>

namespace llsurface
{
// One main-view submission. The draw owns the material and media image
// through issue. Never retain their addresses or a texture name for replay.
struct Pbr
{
    using Transform = LLGLTFMaterial::TextureTransform::Pack;
    LLViewerTexture* base;
    LLViewerTexture* emission;
    F32 cutoff, roughness, metallic, emissive[3];
    Transform transforms[LLGLTFMaterial::GLTF_TEXTURE_INFO_COUNT];

    Pbr(const LLFetchedGLTFMaterial& material, LLViewerTexture* media)
        : base(media ? media : material.mBaseColorTexture.get()),
          emission(media ? media : material.mEmissiveTexture.get()),
          cutoff(material.mAlphaMode == LLGLTFMaterial::ALPHA_MODE_MASK ? material.mAlphaCutoff : -1.f),
          roughness(material.mRoughnessFactor),
          metallic(material.mMetallicFactor),
          emissive{material.mEmissiveColor.mV[0], material.mEmissiveColor.mV[1], material.mEmissiveColor.mV[2]}
    {
        for (U32 i = 0; i < LLGLTFMaterial::GLTF_TEXTURE_INFO_COUNT; ++i)
        {
            material.mTextureTransform[i].getPacked(transforms[i]);
        }
    }
};

// Scope this to a single ordered draw list on the display thread. The
// program retains uniforms across binds, but an outside draw (including
// glow or a custom blend) ends our knowledge of their contents.
class Bindings final
{
public:
    void invalidate()
    {
#if LL_HAS_GL46_DEVICE
        mPalette.reset();
#endif
        mTransformProgram = 0;
        mPoseCount = mNextPose = 0;
    }

    void pbr(LLGLSLShader& shader, const LLFetchedGLTFMaterial& material, LLViewerTexture* media)
    {
        using S = LLShaderMgr;
        using M = LLGLTFMaterial;
        const Pbr draw(material, media);
        auto* white = LLViewerFetchedTexture::sWhiteImagep.get();

        // bindTexture resolves this program's channel. It also keeps the
        // viewer's activity, fallback and sampler bookkeeping coherent.
        // A missing GL name can become a real grey image inside bindFast.
        shader.uniform1f(S::MINIMUM_ALPHA, draw.cutoff);
        shader.bindTexture(S::DIFFUSE_MAP, draw.base ? draw.base : white);
        transform(shader, S::TEXTURE_BASE_COLOR_TRANSFORM, draw, M::GLTF_TEXTURE_INFO_BASE_COLOR);

        // Resolve discard once, after the base bind in case the maps alias.
        auto* normal = material.mNormalTexture.get();
        auto* orm = material.mMetallicRoughnessTexture.get();
        shader.bindTexture(S::BUMP_MAP, normal && normal->getDiscardLevel() <= 4 ?
                           normal : LLViewerFetchedTexture::sFlatNormalImagep.get());
        shader.bindTexture(S::SPECULAR_MAP, orm ? orm : white);
        shader.bindTexture(S::EMISSIVE_MAP, draw.emission ? draw.emission : white);

        // Base colour is already in the vertex stream.
        shader.uniform1f(S::ROUGHNESS_FACTOR, draw.roughness);
        shader.uniform1f(S::METALLIC_FACTOR, draw.metallic);
        shader.uniform3fv(S::EMISSIVE_COLOR, 1, draw.emissive);
        transform(shader, S::TEXTURE_NORMAL_TRANSFORM, draw, M::GLTF_TEXTURE_INFO_NORMAL);
        transform(shader, S::TEXTURE_METALLIC_ROUGHNESS_TRANSFORM, draw, M::GLTF_TEXTURE_INFO_METALLIC_ROUGHNESS);
        transform(shader, S::TEXTURE_EMISSIVE_TRANSFORM, draw, M::GLTF_TEXTURE_INFO_EMISSIVE);
        mTransformProgram = shader.mProgramObject;
    }

    bool skin(LLGLSLShader& shader, LLVOAvatar* avatar, const LLMeshSkinInfo* skin_info)
    {
        if (!avatar || !skin_info)
        {
            invalidate();
            return false;
        }

#if LL_HAS_GL46_DEVICE
        static const LLStaticHashedString selector("displayPose");
        const GLint location = shader.getUniformLocation(selector);
        if (location >= 0)
        {
            // A pose may change under the same skin identity. Ask the
            // display to match the packed bytes, not just the frame.
            const auto& palette = avatar->updateSkinInfoMatrixPalette(skin_info);
            const auto count = palette.mMatrixPalette.size();
            if (palette.mFrame != gFrameCount || !count || count > LL_MAX_JOINTS_PER_MESH_OBJECT ||
                palette.mGLMp.size() != count * 12)
            {
                invalidate();
                return false;
            }
            const auto pose = llgeometry::uploadPalette(&palette, palette.mGLMp.data(), U32(count));
            if (pose.buffer)
            {
                mPalette.bind(shader.mProgramObject, location, pose);
            }
            else
            {
                // Busy, full or inactive. Never reuse an earlier display.
                mPalette.reset();
                shader.uniformMatrix3x4fv(LLShaderMgr::AVATAR_MATRIX, U32(count), false, palette.mGLMp.data());
            }
            return true;
        }
        mPalette.reset();
#endif

        // LLVOAvatar publishes one packed palette per (avatar, skin hash,
        // frame). A shader switch does not overwrite another program's
        // palette. Keep a bounded set of identities, never a borrowed span.
        U32 slot = 0;
        while (slot < mPoseCount && mPoses[slot].program != shader.mProgramObject)
        {
            ++slot;
        }
        if (slot < mPoseCount)
        {
            const auto& pose = mPoses[slot];
            if (pose.frame == gFrameCount && pose.avatar == avatar && pose.skin == skin_info->mHash)
            {
                return true;
            }
        }

        const auto& palette = avatar->updateSkinInfoMatrixPalette(skin_info);
        const auto count = palette.mMatrixPalette.size();
        if (palette.mFrame != gFrameCount || !count || count > LL_MAX_JOINTS_PER_MESH_OBJECT ||
            palette.mGLMp.size() != count * 12)
        {
            return false;
        }
        shader.uniformMatrix3x4fv(LLShaderMgr::AVATAR_MATRIX, U32(count), false, palette.mGLMp.data());
        if (slot == poseLimit)
        {
            slot = mNextPose;
            mNextPose = (mNextPose + 1) % poseLimit;
        }
        else if (slot == mPoseCount)
        {
            ++mPoseCount;
        }
        mPoses[slot] = {shader.mProgramObject, palette.mFrame, avatar, skin_info->mHash};
        return true;
    }

private:
#if LL_HAS_GL46_DEVICE
    PaletteBinding mPalette;
#endif
    // The viewer's uniform4fv cache always issues count > 1. Compare both
    // vec4s, including UV translation, before skipping a transform upload.
    void transform(LLGLSLShader& shader, U32 uniform, const Pbr& draw, U32 slot)
    {
        const auto& packed = draw.transforms[slot];
        auto& last = mTransforms[slot];
        if (mTransformProgram != shader.mProgramObject || !mTransformProgram ||
            std::memcmp(last, packed, sizeof(packed)) != 0)
        {
            shader.uniform4fv(uniform, 2, packed);
            std::memcpy(last, packed, sizeof(packed));
        }
    }

    struct Pose
    {
        U32 program;
        U32 frame;
        const LLVOAvatar* avatar;
        U64 skin;
    };

    static constexpr U32 poseLimit = 4;
    Pose mPoses[poseLimit];
    U32 mPoseCount = 0, mNextPose = 0;
    U32 mTransformProgram = 0;
    Pbr::Transform mTransforms[LLGLTFMaterial::GLTF_TEXTURE_INFO_COUNT];
};
}
