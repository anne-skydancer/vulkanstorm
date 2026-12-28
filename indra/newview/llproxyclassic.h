// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llproxybodysource.h"
#include "llimagegl.h"
#include "llmeshoptimizer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace llproxy
{
// Which skin a decision was made with. A texture that arrives in another
// size gets another name, and its see-through map comes with it.
struct SkinName
{
    const LLImageGL* image=nullptr;
    U32 name=0;
    SkinName()=default;
    explicit SkinName(const LLImageGL* skin) : image(skin), name(skin ? skin->getTexName() : 0) {}
    bool operator==(const SkinName&) const=default;
};

// The mesh of a system body part at the level of detail in use, or null.
inline LLAvatarJointMesh* bodyMesh(const LLVOAvatar& avatar,LLAvatarAppearanceDefines::EMeshIndex id)
{
    const auto* group=avatar.getMeshLODGroup(id);
    if (group)
        for (auto* mesh:group->mMeshParts)
            if (mesh && mesh->getValid()) return mesh->getMeshID()==int(id) ? mesh : nullptr;
    return nullptr;
}

// What an alpha layer hides of the articulated person: a whole section when
// none of its points is shown, a limb or half of the trunk when at least half
// of the points that hang on its bone are hidden. Decided once per skin.
class HiddenLimbs
{
    static constexpr U32 whole=~0u;
    struct Entry { std::array<SkinName,3> skins; std::array<U32,3> gone{}; U32 used=0; };
    std::map<LLUUID,Entry> entries;

    static U32 count(LLAvatarJointMesh& joint)
    {
        auto* mesh=joint.getMesh();
        const auto* image=joint.activeTextureImage();
        if (!image || !mesh || !mesh->getNumVertices() || !mesh->getTexCoords()) return 0;
        U32 shown=0;
        for (U32 i=0;i<mesh->getNumVertices();++i) shown+=image->getMask(mesh->getTexCoords()[i]);
        if (!shown) return whole;
        if (!mesh->hasWeights() || !mesh->getWeights()) return 0;
        // The numbers of avatar_skeleton.xml, as in person::readPose
        struct Bone { int joint; U32 limb; };
        using S=person::Sections;
        static constexpr Bone bones[] = {{59,S::ARM},{60,S::FOREARM},{61,S::HAND},{112,S::THIGH},{113,S::SHIN},{114,S::FOOT},
            {78,S::ARM<<S::limbs},{79,S::FOREARM<<S::limbs},{80,S::HAND<<S::limbs},
            {107,S::THIGH<<S::limbs},{108,S::SHIN<<S::limbs},{109,S::FOOT<<S::limbs},
            {0,S::HIPS},{3,S::CHEST},{6,S::CHEST}};
        const auto& joints=mesh->getReferenceMesh()->mJointRenderData;
        std::map<U32,std::array<int,2>> points; // by limb: all of them, the hidden ones
        for (U32 i=0;i<mesh->getNumVertices();++i)
        {
            const float w=mesh->getWeights()[i];
            if (!bounded(w) || w<0.f || size_t(w+.5f)>=joints.size()) return 0;
            const auto* entry=joints[size_t(w+.5f)];
            if (!entry || !entry->mSkinJoint || !entry->mSkinJoint->mJoint) continue;
            const int number=entry->mSkinJoint->mJoint->getJointNum();
            for (const auto& bone:bones)
                if (bone.joint==number)
                {
                    auto& limb=points[bone.limb];
                    ++limb[0];
                    limb[1]+=!image->getMask(mesh->getTexCoords()[i]);
                }
        }
        U32 gone=0;
        for (const auto& [limb,n]:points) if (2*n[1]>=n[0]) gone|=limb;
        return gone;
    }

public:
    void clear() { entries.clear(); }
    void begin(U32 frame)
    {
        if (!(frame%64u)) std::erase_if(entries,[&](const auto& pair) { return frame-pair.second.used>64; });
    }
    // Leaves in `sections` what the skins show.
    void apply(const LLVOAvatar& avatar,U32 frame,person::Sections& sections)
    {
        using namespace LLAvatarAppearanceDefines;
        const std::array<LLAvatarJointMesh*,3> parts{bodyMesh(avatar,MESH_ID_HEAD),
            bodyMesh(avatar,MESH_ID_UPPER_BODY),bodyMesh(avatar,MESH_ID_LOWER_BODY)};
        std::array<SkinName,3> skins;
        for (int i=0;i<3;++i) if (parts[i]) skins[i]=SkinName(parts[i]->activeTextureImage());
        const auto [it,fresh]=entries.try_emplace(avatar.getID());
        auto& entry=it->second;
        if (fresh || entry.skins!=skins)
        {
            entry.skins=skins;
            for (int i=0;i<3;++i) entry.gone[i]=parts[i] ? count(*parts[i]) : 0;
        }
        entry.used=frame;
        bool* const show[]={&sections.head,&sections.upper,&sections.lower};
        for (int i=0;i<3;++i)
            if (entry.gone[i]==whole) *show[i]=false;
            else sections.gone|=entry.gone[i];
    }
};

// One display-thread owner. The active LOD of each built-in avatar mesh
// owns one index recipe. Morphs and palettes are always read afresh.
class Classic
{
    struct Recipe
    {
        const LLPolyMeshSharedData* topology=nullptr;
        const LLPolyFace* faces=nullptr;
        U32 count=0, triangles=0;
        SkinName skin;
        bool hidden=false; // every triangle: the part casts nothing
        std::vector<U16> source, indices;

        bool select(LLPolyMesh& mesh,const LLImageGL* image)
        {
            const U32 nv=mesh.getNumVertices();
            const auto nf=mesh.getNumFaces();
            if (!nv || nv>65536 || nf<=8 || nf>131072 || !mesh.getFaces()) return false;
            if (topology==mesh.getSharedData() && faces==mesh.getFaces() &&
                count==nv && triangles==U32(nf) && skin==SkinName(image)) return hidden || !indices.empty();

            const auto* coords=mesh.getCoords();
            for (U32 j=0;j<nv;++j)
            {
                const auto* p=coords[j].getF32ptr();
                if (!bounded(p[0]) || !bounded(p[1]) || !bounded(p[2])) return false;
            }
            // What an alpha layer hides goes before the reduction.
            const auto* uv=mesh.getTexCoords();
            const auto shown=[&](const LLVector2& at) { return !image || image->getMask(at); };
            std::vector<U16> input;
            input.reserve(3u*nf);
            for (S32 i=0;i<nf;++i)
            {
                const auto& face=mesh.getFaces()[i];
                for (S32 id:face)
                    if (id<0 || U32(id)>=nv) return false;
                if (hiddenTriangle(shown,uv[face[0]],uv[face[1]],uv[face[2]])) continue;
                for (S32 id:face) input.push_back(U16(id));
            }
            std::vector<U16> reduced(input.size());
            const U32 goal=std::max(8u,U32(input.size()/3u)/3u);
            U64 n=input.size();
            if (n>3u*goal)
                n=LLMeshOptimizer::simplify(reduced.data(),input.data(),input.size(),
                    coords,nv,sizeof(LLVector4a),3u*goal,1.f,false,nullptr);
            else reduced=input; // a few triangles that an alpha layer left
            // An irreducible topology stays ineligible until the LOD changes.
            // Never substitute the original triangle stream.
            Recipe next;
            next.topology=mesh.getSharedData();
            next.faces=mesh.getFaces();
            next.count=nv;
            next.triangles=U32(nf);
            next.skin=SkinName(image);
            next.hidden=input.empty();
            if (n && !(n%3) && (n<input.size() || n<=3u*goal))
            {
                std::vector<S32> local(nv,-1);
                next.indices.reserve(size_t(n));
                for (size_t j=0;j<n;++j)
                {
                    const U16 id=reduced[j];
                    if (id>=nv) return false;
                    if (local[id]<0)
                    {
                        local[id]=S32(next.source.size());
                        next.source.push_back(id);
                    }
                    next.indices.push_back(U16(local[id]));
                }
            }
            *this=std::move(next);
            return hidden || !indices.empty();
        }
    };

    std::array<Recipe,LLAvatarAppearanceDefines::MESH_ID_NUM_INDICES> recipes;
    LLUUID wearer;

    static bool emit(LLAvatarJointMesh& joint,Recipe& recipe,Positions& positions,Indices& indices)
    {
        auto* mesh=joint.getMesh();
        if (!mesh || !mesh->getSharedData() || !mesh->getCoords() ||
            !mesh->getNormals() || !mesh->getTexCoords()) return false;
        auto* reference=mesh->getReferenceMesh();
        if (!reference || !reference->getSharedData() ||
            mesh->getNumVertices()>reference->getNumVertices()) return false;
        const auto* weights=mesh->hasWeights() ? mesh->getWeights() : nullptr;
        if (mesh->hasWeights() && !weights) return false;
        llproxymesh::MeshPart part;
        if (!llproxymesh::body_source::palette(joint,*mesh,part) || part.palette.empty() ||
            !recipe.select(*mesh,joint.activeTextureImage()) || positions.size()>std::numeric_limits<Index>::max()-recipe.source.size())
            return false;
        const auto transform=[&](U32 j) -> const float* {
            return j<part.palette.size() ? part.palette[j].data() : nullptr;
        };
        const Index first=Index(positions.size());
        for (const U16 i:recipe.source)
        {
            llproxymesh::Vertex input;
            if (weights)
            {
                // Classic packed weights interpolate two consecutive joints.
                const float w=weights[i];
                if (!bounded(w) || w<0 || w>=LL_CHARACTER_MAX_JOINTS_PER_MESH) return false;
                const U32 a=U32(w);
                const float t=w-float(a);
                const U32 b=t>0 && a+1<LL_CHARACTER_MAX_JOINTS_PER_MESH ? a+1 : a;
                if (b>=part.palette.size()) return false;
                input.joints={a,b,0,0};
                input.weights={1.f-t,t,0,0};
            }
            const auto* p=mesh->getCoords()[i].getF32ptr();
            Point q;
            if (!bounded(p[0]) || !bounded(p[1]) || !bounded(p[2]) ||
                !skin(p,input,transform,q) || !bounded(q[0]) || !bounded(q[1]) || !bounded(q[2]))
                return false;
            positions.push_back(q);
        }
        for (U16 i:recipe.indices) indices.push_back(first+i);
        return true;
    }

public:
    void clear()
    {
        recipes={};
        wearer.setNull();
    }

    // Return only the sections still needing an articulated substitute.
    // An empty successful outfit is distinct from a failed fit.
    BodyVisibility append(LLVOAvatar& avatar,BodyVisibility body,Positions& positions,Indices& indices)
    {
        using namespace LLAvatarAppearanceDefines;
        if (!on_main_thread() || !avatar.isSelf() || avatar.isDead() || avatar.isControlAvatar() ||
            avatar.isUIAvatar() || !avatar.isBuilt() || avatar.mIsDummy || !avatar.mJellyAnims.empty() ||
            !avatar.getRootJoint()) return body;
        if (wearer!=avatar.getID()) { clear(); wearer=avatar.getID(); }

        // Only visit the viewer's selected groups. A hidden group must
        // never turn a valid fit of another section into a whole person.
        for (int i=0;i<MESH_ID_NUM_INDICES;++i)
        {
            const auto id=EMeshIndex(i);
            if (!body.has(id)) continue;
            const auto* group=avatar.getMeshLODGroup(id);
            if (!group || !group->isMeshVisible()) continue;
            for (auto* mesh:group->mMeshParts)
            {
                if (!mesh || !mesh->getValid()) continue;
                if (mesh->getMeshID()!=i) break;
                const auto first=positions.size(), base=indices.size();
                if (!mesh->isMeshVisible() || emit(*mesh,recipes[i],positions,indices))
                    body.visible&=~BodyVisibility::bit(id);
                else
                {
                    positions.resize(first);
                    indices.resize(base);
                }
                break;
            }
        }
        return body;
    }
};
}
