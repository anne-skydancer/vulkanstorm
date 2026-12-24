// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llfetchedgltfmaterial.h"
#include "llmaterial.h"
#include "llmeshoptimizer.h"
#include "lltextureentry.h"
#include "render_extract/mesh_source.h"

#include <array>
#include <cmath>
#include <list>
#include <map>
#include <tuple>
#include <vector>

namespace llcomposite
{
// glTF OPAQUE ignores base alpha. A mask at threshold zero passes
// even a zero-alpha texel, so both reduce to constant coverage.
inline bool solid(const LLGLTFMaterial& material)
{
    return material.mAlphaMode==LLGLTFMaterial::ALPHA_MODE_OPAQUE ||
           (material.mAlphaMode==LLGLTFMaterial::ALPHA_MODE_MASK && material.mAlphaCutoff==0.f);
}

struct Part
{
    U32 first = 0, count = 0; // index units in the complete avatar stream
    U32 texture = 0;          // current GL name, zero for opaque or unknown
    float cutoff = .5f, alpha = 1.f;
    int mode = 0;             // solid, blend, mask, uncertain
};

// Display thread only. Keep bind-pose index selections, never a posed
// vertex, GL name, material or viewer object between calls.
class Attachments
{
    using Position = std::array<float,3>;
    using UV = std::array<float,2>;
    using Palette = std::vector<render_extract::Matrix>;
    using Key = std::tuple<LLUUID,S32,S32,S32,S32,bool,std::uintptr_t,std::uintptr_t>;
    struct Selection
    {
        std::vector<U16> source;
        std::vector<U16> indices;
        std::list<Key>::iterator age;
        size_t bytes() const { return (source.capacity()+indices.capacity())*sizeof(U16); }
    };
    std::list<Key> mAge;
    std::map<Key,Selection> mCache;
    size_t mBytes = 0;
    U32 mBuilt = 0;
    static constexpr U32 BUILD_TRIANGLES = 98304;
    static constexpr size_t MAX_BYTES = 32u<<20;

    struct Surface
    {
        Part part;
        bool pbr = false;
        float sx = 1, sy = 1, tx = 0, ty = 0, c = 1, s = 0;

        UV transform(const LLVector2& raw) const
        {
            const float x = pbr ? raw.mV[0]*sx : raw.mV[0]-.5f;
            const float y = pbr ? (1-raw.mV[1])*sy : raw.mV[1]-.5f;
            const float u = c*x+s*y, v = c*y-s*x;
            if (pbr) return {u+tx,1-(v+ty)};
            return {u*sx+.5f+tx,v*sy+.5f+ty};
        }

        bool read(LLVOVolume& volume, const LLFace& face, U8 offset)
        {
            const auto* te = volume.getTE(offset);
            if (!te) return false;
            LLViewerTexture* image = nullptr;
            float angle = 0;
            if (const auto* mat = te->getGLTFRenderMaterial())
            {
                pbr = true;
                if (solid(*mat)) return true;
                part.alpha = mat->mBaseColor.mV[3];
                part.mode = static_cast<int>(mat->mAlphaMode);
                part.cutoff = mat->mAlphaCutoff;
                if (!part.mode || part.alpha==0) return true;
                constexpr auto base = LLGLTFMaterial::GLTF_TEXTURE_INFO_BASE_COLOR;
                const auto& id = mat->mTextureId[base];
                if (id.isNull()) image = LLViewerFetchedTexture::sWhiteImagep.get();
                else
                {
                    auto* fetched = dynamic_cast<const LLFetchedGLTFMaterial*>(mat);
                    if (!fetched || !fetched->mBaseColorTexture ||
                        fetched->mBaseColorTexture->getID()!=id) return false;
                    image = fetched->mBaseColorTexture.get();
                }
                const auto& uv = mat->mTextureTransform[base];
                sx = uv.mScale.mV[0]; sy = uv.mScale.mV[1];
                tx = uv.mOffset.mV[0]; ty = uv.mOffset.mV[1];
                angle = uv.mRotation;
            }
            else
            {
                part.alpha = te->getColor().mV[3];
                if (part.alpha==0) return true;
                image = volume.getTEImage(offset);
                if (part.alpha<1) part.mode = 1;
                else if (const auto legacy = te->getMaterialParams())
                {
                    part.mode = legacy->getDiffuseAlphaMode();
                    if (part.mode==LLMaterial::DIFFUSE_ALPHA_MODE_EMISSIVE) part.mode = 0;
                    part.cutoff = legacy->getAlphaMaskCutoff()/255.f;
                }
                else
                {
                    if (!image || !image->hasGLTexture() || image->isMissingAsset() ||
                        image==LLViewerFetchedTexture::sDefaultImagep.get()) return false;
                    const auto channels = image->getComponents();
                    if (channels!=3 && channels!=4 && channels!=2) return false;
                    part.mode = channels==3 ? 0 : 1;
                }
                if (!part.mode) return true;
                if (te->getTexGen()!=LLTextureEntry::TEX_GEN_DEFAULT) return false;
                sx = te->getScaleS(); sy = te->getScaleT();
                tx = te->getOffsetS(); ty = te->getOffsetT();
                angle = te->getRotation();
            }
            if ((part.mode!=1 && part.mode!=2) || te->hasMedia() || face.mTextureMatrix ||
                face.isState(LLFace::TEXTURE_ANIM) || !image || image->isMissingAsset() ||
                image==LLViewerFetchedTexture::sDefaultImagep.get() || !image->hasGLTexture() ||
                !render_extract::meshFinite(angle)) return false;
            part.texture = image->getTexName();
            c = std::cos(angle);
            s = std::sin(angle);
            return part.texture!=0;
        }
    };

    // Only loaded mesh assets have persistent topology. Include the
    // installed streams in the key to invalidate a reloaded/reordered LOD.
    // Mutable procedural prims take the original index path below.
    const Selection* select(const LLVolume& mesh, S32 face, const LLVolumeFace& f, bool cards)
    {
        const Key key{mesh.getParams().getSculptID(),mesh.getSculptLevel(),face,
                      f.mNumVertices,f.mNumIndices,cards,
                      reinterpret_cast<std::uintptr_t>(f.mPositions),
                      reinterpret_cast<std::uintptr_t>(f.mIndices)};
        if (auto it=mCache.find(key); it!=mCache.end())
        {
            mAge.splice(mAge.begin(),mAge,it->second.age);
            return &it->second;
        }
        const U32 triangles = U32(f.mNumIndices/3);
        if (mBuilt && mBuilt+triangles>BUILD_TRIANGLES) { ++deferred; return nullptr; }
        mBuilt += triangles;
        for (S32 i=0; i<f.mNumIndices; ++i) if (f.mIndices[i]>=f.mNumVertices) return nullptr;
        for (S32 i=0; i<f.mNumVertices; ++i)
        {
            const auto* p = f.mPositions[i].getF32ptr();
            for (int j=0; j<3; ++j)
                if (!render_extract::meshFinite(p[j]) || std::abs(p[j])>1.e6f) return nullptr;
        }
        // Matching mask/blend owners must select the same triangles. Keep
        // topology constraints on all UV-sensitive cards, even when the
        // result exceeds the triangle goal. Never erase a small part.
        const U32 goal = std::max(8u,triangles/(cards ? 12u : 32u));
        std::vector<U16> indices(f.mNumIndices);
        const auto count = LLMeshOptimizer::simplify(indices.data(),f.mIndices,f.mNumIndices,
            f.mPositions,f.mNumVertices,sizeof(LLVector4a),3u*goal,1.f,!cards,nullptr);
        if (count>indices.size() || count%3) return nullptr;
        if (!count) std::copy_n(f.mIndices,f.mNumIndices,indices.data());
        else indices.resize(size_t(count));
        Selection part;
        std::vector<S32> local(f.mNumVertices,-1);
        part.indices.reserve(indices.size());
        for (U16 i:indices)
        {
            if (i>=f.mNumVertices) return nullptr;
            if (local[i]<0)
            {
                local[i] = S32(part.source.size());
                part.source.push_back(i);
            }
            part.indices.push_back(U16(local[i]));
        }
        while (mCache.size()>=16384 || mBytes+part.bytes()>MAX_BYTES)
        {
            auto victim = mCache.find(mAge.back());
            mBytes -= victim->second.bytes();
            mCache.erase(victim);
            mAge.pop_back();
        }
        mAge.push_front(key);
        part.age = mAge.begin();
        mBytes += part.bytes();
        return &mCache.emplace(key,std::move(part)).first->second;
    }

    static bool pose(const LLVolumeFace& f, S32 i, bool rigged, const Palette& palette, Position& out)
    {
        const auto* p = f.mPositions[i].getF32ptr();
        render_extract::Vertex input;
        if (rigged && !render_extract::mesh_source::unpackInfluences(f.mWeights[i],palette.size(),input))
            return false;
        // Normalize after accumulation, including translation. A weight
        // sum one ULP off would otherwise be visible on a high sky platform.
        std::array<double,3> xyz{};
        double total = 0;
        for (int j=0; j<(rigged ? 4 : 1); ++j)
        {
            const double w = input.weights[j];
            if (!w) continue;
            total += w;
            const auto& m = palette[input.joints[j]];
            for (int a=0; a<3; ++a)
                xyz[a] += w*(double(m[a])*p[0]+double(m[a+4])*p[1]+double(m[a+8])*p[2]+m[a+12]);
        }
        if (!(total>0)) return false;
        for (int a=0; a<3; ++a)
        {
            out[a] = float(xyz[a]/total);
            if (!render_extract::meshFinite(out[a])) return false;
        }
        return true;
    }

public:
    Attachments() = default;
    Attachments(const Attachments&) = delete;
    Attachments& operator=(const Attachments&) = delete;
    U32 deferred=0;
    void beginFrame() { mBuilt = deferred = 0; }
    void clear()
    {
        mCache.clear();
        mAge.clear();
        mBytes = mBuilt = 0;
    }

    bool append(LLVOVolume& volume, std::vector<Position>& vertices, std::vector<U32>& indices,
                std::vector<UV>& uvs, std::vector<Part>& parts)
    {
        if (!on_main_thread() || volume.isDead() || !volume.isAttachment() || volume.isHUDAttachment() ||
            volume.mGLTFAsset || volume.isAnimatedObject() || volume.isFlexibleFast() ||
            !volume.mTEImages || volume.isNoLOD() || uvs.size()!=vertices.size()) return false;
        const auto* d = volume.mDrawable.get();
        const auto* mesh = volume.getVolume();
        if (!d || d->isDead() || d->isNew() || !mesh ||
            d->isState(LLDrawable::INVISIBLE | LLDrawable::FORCE_INVISIBLE)) return false;
        const bool rigged = d->isState(LLDrawable::RIGGED);
        const auto* skin = volume.getSkinInfo();
        auto* avatar = rigged ? volume.getAvatar() : nullptr;
        const bool imported = volume.isMesh();
        if (imported && (!mesh->isMeshAssetLoaded() ||
            (!skin && !volume.isSkinInfoUnavaliable()))) return false;
        Palette palette;
        if (rigged)
        {
            if (!skin || !avatar || avatar->isDead() ||
                !render_extract::mesh_source::skinTransforms(*avatar,*skin,palette)) return false;
        }
        else if (skin || !render_extract::mesh_source::rigidTransform(volume,*d,palette)) return false;

        const size_t start = vertices.size(), first = indices.size(), base = parts.size();
        const auto reject = [&] {
            vertices.resize(start); uvs.resize(start); indices.resize(first); parts.resize(base);
            return false;
        };
        const S32 count = mesh->getNumVolumeFaces();
        if (count<=0 || count!=d->getNumFaces() || count>volume.getNumTEs()) return false;
        std::array<bool,256> seen{};
        for (S32 i=0; i<count; ++i)
        {
            const auto* face = d->getFace(i);
            const S32 off = face ? face->getTEOffset() : -1;
            if (off<0 || off>=count || seen[off]) return reject();
            seen[off] = true;
            const auto& f = mesh->getVolumeFace(off);
            if (f.mNumVertices==1 && f.mNumIndices==3 && f.mIndices &&
                !(f.mIndices[0]|f.mIndices[1]|f.mIndices[2])) continue;
            Surface surface;
            Part& part = surface.part;
            if (!surface.read(volume,*face,U8(off)) ||
                !(part.alpha>=0 && part.alpha<=1 && part.cutoff>=0 && part.cutoff<=1) ||
                (part.mode && !f.mTexCoords))
            {
                // Preserve the actual silhouette but never treat an unknown
                // alpha surface as confirmed opaque or transparent.
                part = Part{};
                part.mode = 3;
            }
            if (part.alpha==0) continue;
            if (f.mNumVertices<3 || f.mNumVertices>65536 || f.mNumVertices>f.mNumAllocatedVertices ||
                f.mNumIndices<3 || f.mNumIndices>3*131072 || f.mNumIndices%3 || !f.mIndices ||
                !f.mPositions || face->isState(LLFace::RIGGED)!=rigged ||
                (rigged && (!f.mWeights || face->mSkinInfo.get()!=skin || face->mAvatar!=avatar)))
                return reject();

            const Selection* selection = nullptr;
            if (imported && part.mode!=3 && f.mNumIndices>3*32 && mesh->getParams().getSculptID().notNull())
            {
                selection = select(*mesh,off,f,part.mode!=0);
                if (!selection) return reject();
            }
            const U32 n = selection ? U32(selection->source.size()) : U32(f.mNumVertices);
            part.count = selection ? U32(selection->indices.size()) : U32(f.mNumIndices);
            if (vertices.size()+n>2000000u || indices.size()+part.count>12000000u) return reject();
            const U32 origin = U32(vertices.size());
            part.first = U32(indices.size());
            for (U32 j=0; j<n; ++j)
            {
                const S32 id = selection ? S32(selection->source[j]) : S32(j);
                Position xyz;
                if (!pose(f,id,rigged,palette,xyz)) return reject();
                const UV uv = (part.mode==1 || part.mode==2) ? surface.transform(f.mTexCoords[id]) : UV{};
                if (!render_extract::meshFinite(uv[0]) || !render_extract::meshFinite(uv[1])) return reject();
                vertices.push_back(xyz);
                uvs.push_back(uv);
            }
            for (U32 j=0; j<part.count; ++j)
            {
                const U32 id = selection ? selection->indices[j] : f.mIndices[j];
                if (id>=n) return reject();
                indices.push_back(origin+id);
            }
            parts.push_back(part);
        }
        return true;
    }
};
}
