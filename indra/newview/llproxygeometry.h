// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifndef LLPROXY_GEOMETRY_FIXTURE
#include "llproxyperson.h"
#include "llcontrolavatar.h"
#include "llviewerobjectlist.h"
#include "llviewerjointattachment.h"
#include "lltextureentry.h"
#include "llgltfmaterial.h"
#include "llproxymeshsource.h"
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cstdint>
#include <map>
#include <tuple>
#include <vector>

namespace llproxy
{
using Point = std::array<float,3>;
using Index = std::uint32_t;
using Positions = std::vector<Point>;
using Indices = std::vector<Index>;

inline bool bounded(float x)
{
    return (std::bit_cast<std::uint32_t>(x)&0x7fffffffu)<=0x49800000u;
}

// Each patch selects bind-pose representatives for the eight corners
// and six sides of a closed shell. Only these point numbers persist.
// The template indices below never come from the creator's triangle list.
struct Selection
{
    static constexpr Index points=14, triangles=24, maxPatches=4;
    std::array<std::uint16_t,points*maxPatches> ids{};
    Index patches=0;
    struct Sample { Point p; std::uint16_t id; };

    void fit(Sample* first,Sample* last,Index depth)
    {
        Point lo=first->p, hi=lo, center, half;
        for (auto* it=first+1;it!=last;++it)
            for (int k=0;k<3;++k)
            {
                lo[k]=std::min(lo[k],it->p[k]);
                hi[k]=std::max(hi[k],it->p[k]);
            }
        for (int k=0;k<3;++k)
        {
            center[k]=.5f*(lo[k]+hi[k]);
            half[k]=.5f*(hi[k]-lo[k]);
        }
        // Split long or disconnected pieces before taking a convex span.
        // Fixed midplanes make the partition independent of the animation.
        const auto axis=std::max_element(half.begin(),half.end())-half.begin();
        if (depth && last-first>=32 && half[axis]>1.e-6f)
        {
            auto* mid=std::partition(first,last,[&](const Sample& s){return s.p[axis]<center[axis];});
            if (mid-first>=8 && last-mid>=8)
            {
                fit(first,mid,depth-1);
                fit(mid,last,depth-1);
                return;
            }
        }
        auto* dst=ids.data()+points*patches++;
        std::array<float,points> best;
        best.fill(-1.e9f);
        for (auto* it=first;it!=last;++it)
        {
            Point q;
            for (int k=0;k<3;++k) q[k]=(it->p[k]-center[k])/std::max(half[k],1.e-6f);
            const auto consider=[&](Index j,float score) {
                if (score>best[j]) { best[j]=score; dst[j]=it->id; }
            };
            const float norm=q[0]*q[0]+q[1]*q[1]+q[2]*q[2];
            for (Index j=0;j<8;++j)
                consider(j,(j&1?q[0]:-q[0])+(j&2?q[1]:-q[1])+(j&4?q[2]:-q[2]));
            for (Index k=0;k<3;++k)
            {
                consider(8+2*k,-q[k]-.2f*norm);
                consider(9+2*k, q[k]-.2f*norm);
            }
        }
    }

    template<class Read>
    bool build(Index indexCount, Index vertexCount, Read read)
    {
        patches=0;
        if (!indexCount || indexCount%3 || !vertexCount || vertexCount>65536) return false;
        // A bounded stratified sample of referenced vertices only. Avoid
        // a fixed stride that repeatedly hits the same triangle corner.
        Sample samples[192];
        const Index n=std::min(indexCount,192u);
        for (Index j=0;j<n;++j)
        {
            const auto start=Index(std::uint64_t(j)*indexCount/n);
            const auto end=Index(std::uint64_t(j+1)*indexCount/n);
            auto& s=samples[j];
            if (!read(start+(j*2654435761u)%(end-start),s.id,s.p) || s.id>=vertexCount ||
                !bounded(s.p[0]) || !bounded(s.p[1]) || !bounded(s.p[2])) return false;
        }
        fit(samples,samples+n,indexCount>=1536 ? 2 : indexCount>=192 ? 1 : 0);
        return patches!=0;
    }

    static void shell(Indices& out,Index first)
    {
        for (Index axis=0;axis<3;++axis)
        {
            const Index u=1u<<((axis+1)%3), v=1u<<((axis+2)%3);
            for (Index side=0;side<2;++side)
            {
                const Index a=side<<axis;
                const Index ring[]={a,a+(side?u:v),a+u+v,a+(side?v:u),a};
                for (Index j=0;j<4;++j)
                {
                    out.push_back(first+8+2*axis+side);
                    out.push_back(first+ring[j]);
                    out.push_back(first+ring[j+1]);
                }
            }
        }
    }

    template<class Pose>
    bool emit(Positions& positions,Indices& indices,Pose pose) const
    {
        const Index first=Index(positions.size());
        if (!patches || patches>maxPatches) return false;
        for (Index j=0;j<points*patches;++j)
        {
            Point p;
            if (!pose(ids[j],p) || !bounded(p[0]) || !bounded(p[1]) || !bounded(p[2]))
            {
                positions.resize(first);
                return false;
            }
            positions.push_back(p);
        }
        for (Index j=0;j<patches;++j) shell(indices,first+j*points);
        return true;
    }
};

// Normalize translation as well as rotation. At high region elevations
// even a small error in the original weight sum is otherwise significant.
template<class Influence,class Transform>
bool skin(const float* p,const Influence& vertex,Transform transform,Point& result)
{
    double sum=0;
    std::array<double,3> xyz{};
    for (int j=0;j<4;++j)
    {
        const double w=vertex.weights[j];
        if (!w) continue;
        const auto* m=transform(vertex.joints[j]);
        if (!m || w<0) return false;
        sum+=w;
        for (int k=0;k<3;++k)
            xyz[k]+=w*(double(m[k])*p[0]+double(m[k+4])*p[1]+double(m[k+8])*p[2]+m[k+12]);
    }
    if (!(sum>0)) return false;
    for (int k=0;k<3;++k) result[k]=float(xyz[k]/sum);
    return true;
}

}

#ifndef LLPROXY_GEOMETRY_FIXTURE
#include "llmaterial.h"
#include "llproxyvisibility.h"
#include "llproxyclassic.h"
#include "llproxyfit.h"
#include "llproxyskins.h"

namespace llproxy
{
// Display-thread owner. The cache retains neither posed vertices nor
// strong references to viewer objects. Dirty bones are read once per
// avatar, independently of visibility to the main camera.
class Geometry
{
    using Key=std::tuple<LLUUID,S32,S32,S32,S32,std::uintptr_t,std::uintptr_t>;
    struct Entry { Selection selection; U32 age; };
    std::map<Key,Entry> cache;
    Skins skins;
    Classic classic;
    HiddenLimbs limbs;
    Fitted fitted, crowd{true};
    bool own=false, wearer=false;
    // Another avatar's worn meshes. Filled and emptied within one append().
    struct Piece { LLVOVolume* object; const LLViewerObject* root; float size; U32 order; };
    std::vector<Piece> worn;
    // The faces of another avatar that cast, the largest piece first. Going
    // through a whole outfit costs far more than posing what casts, so that
    // is done every planFrames. Between, a piece that went away or is hidden
    // stops at once, and a new one waits for the next list. Ids, not
    // references: this never keeps an object alive.
    struct Planned { LLUUID object; U32 faces; };
    struct Plan { std::vector<Planned> pieces; U32 due=0, used=0; bool listed=false; };
    std::map<LLUUID,Plan> plans;
    // The largest box seen of each worn mesh. A lower LOD can have a smaller
    // one, and the order of the pieces must not follow the camera.
    std::map<LLUUID,std::array<Point,2>> boxes;
    U32 frame=0,work=0,patches=0,visited=0;
    static constexpr U32 cacheLimit=16384, buildLimit=192, patchLimit=48;
    static constexpr U32 avatarLimit=128, visitLimit=80;
    bool full() const
    {
        return own ? visited>=1024 : visited>=visitLimit || (!wearer && patches>=patchLimit);
    }
    std::array<LLMatrix4a,LL_CHARACTER_MAX_ANIMATED_JOINTS> world;
    std::bitset<LL_CHARACTER_MAX_ANIMATED_JOINTS> haveWorld;
    std::array<LLMatrix4a,LL_MAX_JOINTS_PER_MESH_OBJECT> transforms;
    std::bitset<LL_MAX_JOINTS_PER_MESH_OBJECT> ready;
    std::vector<llproxymesh::Matrix> rigid;

    const Selection* select(const LLVolume& mesh,S32 face,const LLVolumeFace& f)
    {
        const auto& id=mesh.getParams().getSculptID();
        if (id.isNull()) return nullptr;
        const Key key{id,mesh.getSculptLevel(),face,f.mNumVertices,f.mNumIndices,
                      reinterpret_cast<std::uintptr_t>(f.mPositions),
                      reinterpret_cast<std::uintptr_t>(f.mIndices)};
        if (auto it=cache.find(key);it!=cache.end())
        {
            ++stats.hits;
            it->second.age=frame;
            return &it->second.selection;
        }
        if (stats.builds>=buildLimit || cache.size()>=cacheLimit)
        {
            ++stats.deferred;
            return nullptr;
        }
        ++stats.builds;
        Selection part;
        if (!part.build(f.mNumIndices,f.mNumVertices,[&](U32 j,U16& i,Point& p) {
            i=f.mIndices[j];
            if (i>=f.mNumVertices) return false;
            std::copy_n(f.mPositions[i].getF32ptr(),3,p.begin());
            return true;
        })) return nullptr;
        return &cache.emplace(key,Entry{part,frame}).first->second.selection;
    }

    const float* transform(LLVOAvatar& avatar,const LLMeshSkinInfo& skin,
                           const LLVOAvatar::MatrixPaletteCache* palette,U32 j)
    {
        if (j>=transforms.size() || j>=skin.mInvBindMatrix.size()) return nullptr;
        if (!ready[j])
        {
            LLMatrix4a m;
            if (palette) m=palette->mMatrixPalette[j];
            else
            {
                if (!skin.mJointNumsInitialized || j>=skin.mJointNums.size()) return nullptr;
                const auto k=U32(skin.mJointNums[j]);
                if (k>=world.size()) return nullptr;
                if (!haveWorld[k])
                {
                    if (!llproxymesh::mesh_source::jointWorld(avatar.getJoint(S32(k)),world[k])) return nullptr;
                    haveWorld.set(k);
                }
                matMulUnsafe(skin.mInvBindMatrix[j],world[k],m);
            }
            matMulUnsafe(skin.mBindShapeMatrix,m,transforms[j]);
            ready.set(j);
        }
        return transforms[j].getF32ptr();
    }

    // Takes the given faces. Returns all but those the wearer has no room
    // for. A hidden face stays: scripts swap the faces of one piece.
    U32 volume(LLVOAvatar& avatar,LLViewerObject* obj,const LLViewerObject* root,U32 wanted=~0u)
    {
        ++visited;
        auto* v=dynamic_cast<LLVOVolume*>(obj);
        if (!v || v->isDead() || v->isHUDAttachment() || v->mGLTFAsset ||
            v->isFlexibleFast() || v->isNoLOD() || !v->isMesh() ||
            (avatar.isControlAvatar() ? !v->isAnimatedObject() || v->getControlAvatar()!=&avatar :
             !wornLampPart<LLViewerObject>(v,root))) return 0;
        const auto* d=v->mDrawable.get();
        const auto* mesh=v->getVolume();
        const auto* binding=v->getSkinInfo();
        if (!d || d->isDead() || d->isNew() || !mesh || !mesh->isMeshAssetLoaded() ||
            d->isState(LLDrawable::INVISIBLE | LLDrawable::FORCE_INVISIBLE) ||
            bool(d->isState(LLDrawable::RIGGED))!=bool(binding) ||
            v->lacksSkin()) { ++stats.skipped; return wanted; }
        const LLVOAvatar::MatrixPaletteCache* palette=nullptr;
        const size_t sourceJoints=binding ? binding->mJointNames.size() : 1;
        size_t joints=1;
        const bool stable=wearer && !v->mIsLocalMesh && !mesh->isUnique();
        if (binding)
        {
            if (stable && binding->mMeshID!=mesh->getParams().getSculptID())
            { ++stats.skipped; return wanted; }
            joints=std::min(sourceJoints,transforms.size());
            if (own && (!joints || binding->mInvBindMatrix.size()<joints))
            { ++stats.skipped; return wanted; }
            const auto& current=avatar.mMatrixPaletteCache;
            auto it=current.find(binding->mHash);
            if (it!=current.end() && it->second.mFrame==gFrameCount &&
                it->second.mMatrixPalette.size()==joints) palette=&it->second;
            ready.reset();
        }
        else
        {
            rigid.clear();
            if (!llproxymesh::mesh_source::rigidTransform(*v,*d,rigid)) { ++stats.skipped; return wanted; }
        }
        const S32 count=mesh->getNumVolumeFaces();
        if (count<=0 || count>d->getNumFaces() || count>v->getNumTEs()) { ++stats.skipped; return wanted; }
        U32 taken=0;
        for (S32 i=0;i<count && (wearer || patches<patchLimit);++i)
        {
            const U32 bit=i<32 ? 1u<<i : 0u;
            if (bit && !(wanted&bit)) continue;
            const auto* face=d->getFace(i);
            const auto* te=v->getTE(U8(i));
            if (!face || !te || face->getTEOffset()!=i) { ++stats.skipped; continue; }
            taken|=bit;
            if (!faceVisible(*te)) continue;
            const auto& f=mesh->getVolumeFace(i);
            if (f.mNumVertices<1 || f.mNumVertices>65536 || f.mNumVertices>f.mNumAllocatedVertices ||
                f.mNumIndices<3 || f.mNumIndices>393216 || !f.mIndices || !f.mPositions ||
                (binding && (face->mAvatar!=&avatar || face->mSkinInfo.get()!=binding)))
            { ++stats.skipped; continue; }
            // A valid lower LOD may have LLVolume's NoGeometry sentinel
            // on this material slot. It can consume a fit, never create one.
            const bool omitted=stable && f.mNumVertices==1 && f.mNumIndices==3 &&
                               !(f.mIndices[0]|f.mIndices[1]|f.mIndices[2]);
            if (!omitted && (f.mNumVertices<3 || (binding && !f.mWeights)))
            { ++stats.skipped; continue; }
            const auto matrix=[&](U32 k) -> const float* {
                if (k>=joints) return nullptr;
                return binding ? transform(avatar,*binding,palette,k) : rigid[0].data();
            };
            if (wearer)
            {
                const auto read=[&](U16 j,Fitted::Bind& dst) {
                    if (omitted || j>=f.mNumVertices) return false;
                    std::copy_n(f.mPositions[j].getF32ptr(),3,dst.position.begin());
                    if (binding)
                    {
                        llproxymesh::Vertex input;
                        if (!llproxymesh::mesh_source::unpackInfluences(f.mWeights[j],sourceJoints,input))
                            return false;
                        dst.joints=input.joints;
                        dst.weights=input.weights;
                    }
                    return true;
                };
                if ((own ? fitted : crowd).append(*mesh,i,f,stable,binding ? U32(joints) : 0u,
                                                  positions,indices,read,matrix,stats)) continue;
                if (own || omitted) { ++stats.skipped; continue; }
                // Another avatar's piece that is small, still waits for its
                // fit or no longer fits in the budget has a coarse shell.
            }
            const auto pose=[&](U16 j,Point& out) {
                if (j>=f.mNumVertices) return false;
                llproxymesh::Vertex input;
                if (binding && !llproxymesh::mesh_source::unpackInfluences(f.mWeights[j],sourceJoints,input))
                    return false;
                return skin(f.mPositions[j].getF32ptr(),input,matrix,out);
            };
            if (patches>=patchLimit)
            {
                if (!crowd.waiting) taken&=~bit;
                ++stats.skipped;
                continue;
            }
            const auto* part=select(*mesh,i,f);
            if (!part || patches+part->patches>patchLimit ||
                !part->emit(positions,indices,pose)) { ++stats.skipped; continue; }
            patches+=part->patches;
            ++stats.parts;
        }
        return taken;
    }

    void linkset(LLVOAvatar& avatar,LLViewerObject* root)
    {
        if (!root || root->isDead()) return;
        volume(avatar,root,root);
        for (const auto& child:root->getChildren())
        {
            if (full()) break;
            volume(avatar,child.get(),root);
        }
    }

    void gather(LLVOAvatar& avatar,LLViewerObject* object,const LLViewerObject* root)
    {
        auto* v=dynamic_cast<LLVOVolume*>(object);
        if (!v || worn.size()>=1024 || !v->isMesh() || !wornLampPart<LLViewerObject>(v,root)) return;
        const auto* mesh=v->getVolume();
        if (!mesh) return;
        const bool loaded=mesh->isMeshAssetLoaded(); // one that is not comes last, until the next list
        auto& [lo,hi]=boxes[mesh->getParams().getSculptID()];
        bool visible=false;
        const S32 count=loaded ? std::min<S32>(mesh->getNumVolumeFaces(),v->getNumTEs()) : 0;
        for (S32 i=0;i<count;++i)
        {
            const auto& f=mesh->getVolumeFace(i);
            const auto* te=v->getTE(U8(i));
            if (f.mNumVertices<3 || !f.mExtents || !te || !faceVisible(*te)) continue;
            visible=true;
            for (int k=0;k<3;++k)
            {
                lo[k]=std::min(lo[k],f.mExtents[0][k]);
                hi[k]=std::max(hi[k],f.mExtents[1][k]);
            }
        }
        if (loaded && !visible) return;
        Point axes{};
        if (const auto* binding=v->getSkinInfo())
        {
            // Without its joints the mesh cannot be posed yet: it comes last.
            auto* joint=binding->mInvBindMatrix.empty() || !binding->mJointNumsInitialized || binding->mJointNums.empty() ?
                nullptr : avatar.getJoint(S32(binding->mJointNums[0]));
            if (joint)
            {
                LLMatrix4a bind;
                matMulUnsafe(binding->mBindShapeMatrix,binding->mInvBindMatrix[0],bind);
                axes=bindAxes(bind.getF32ptr(),joint->getScale().mV);
            }
        }
        else std::copy_n(v->getScale().mV,3,axes.begin());
        worn.push_back({v,root,wornSize({hi[0]-lo[0],hi[1]-lo[1],hi[2]-lo[2]},axes),U32(worn.size())});
    }

    // Another avatar's worn meshes. The body and the large garments come
    // first, whatever point they are worn on, for each has a small budget.
    void outfit(LLVOAvatar& avatar)
    {
        crowd.nextWearer();
        auto& plan=plans[avatar.getID()];
        plan.used=frame;
        if (plan.listed && frame<plan.due)
        {
            for (const auto& piece:plan.pieces)
            {
                auto* object=gObjectList.findObject(piece.object);
                if (object && !object->isDead() && object->getAvatar()==&avatar)
                    volume(avatar,object,object->getRootEdit(),piece.faces);
            }
            return;
        }
        plan.listed=true;
        plan.due=nextPlan(frame,avatar.getID().mData[UUID_BYTES-1]);
        plan.pieces.clear();
        for (const auto& entry:avatar.mAttachmentPoints)
        {
            const auto* point=entry.second;
            if (!point || point->getIsHUDAttachment()) continue;
            for (const auto& root:point->mAttachedObjects)
            {
                if (!root || root->isDead()) continue;
                gather(avatar,root.get(),root.get());
                for (const auto& child:root->getChildren()) gather(avatar,child.get(),root.get());
            }
        }
        largestFirst(worn);
        for (const auto& piece:worn)
        {
            if (full()) { ++stats.deferred; break; }
            if (const U32 faces=volume(avatar,piece.object,piece.root)) plan.pieces.push_back({piece.object->getID(),faces});
        }
        worn.clear();
    }

    bool fallback(LLVOAvatar& avatar)
    {
        const auto& origin=avatar.getPositionAgent();
        if (!bounded(origin[0]) || !bounded(origin[1]) || !bounded(origin[2])) return false;
        const auto first=U32(positions.size());
        constexpr float radius[]={.16f,.24f,.83f};
        for (U32 j=0;j<Selection::points;++j)
        {
            Point p;
            for (U32 k=0;k<3;++k)
            {
                const float t=j<8 ? (j&(1u<<k) ? .56f : -.56f) :
                    (j==8+2*k ? -1.f : j==9+2*k ? 1.f : 0.f);
                p[k]=origin[k]+radius[k]*t;
            }
            positions.push_back(p);
        }
        Selection::shell(indices,first);
        ++stats.fallbacks;
        return true;
    }

public:
    Positions positions;
    Indices indices;
    struct Metrics
    {
        U32 bodies=0,fallbacks=0,parts=0,skipped=0,builds=0,hits=0,deferred=0,vertices=0,triangles=0;
        U32 fitted=0,fittedTriangles=0;
    } stats;
    // The person's closed skin, when the last append() used one: its triangles
    // are not in `indices`. The stamp changes with every new skin.
    const std::vector<U32>* closed=nullptr;
    U64 stamp=0;

    void begin()
    {
        ++frame;
        stats={};
        skins.begin(frame);
        fitted.begin();
        crowd.begin();
        work=0;
        positions.clear();
        indices.clear();
        if (boxes.size()>=cacheLimit) boxes.clear();
        limbs.begin(frame);
        if (!(frame%64u)) std::erase_if(plans,[&](const auto& pair){ return frame-pair.second.used>64; });
        if (cache.size()>=cacheLimit-buildLimit)
            std::erase_if(cache,[&](const auto& pair){ return frame-pair.second.age>2; });
    }
    void clear()
    {
        cache.clear();
        boxes.clear();
        plans.clear();
        classic.clear();
        limbs.clear();
        skins.clear();
        fitted.clear();
        crowd.clear();
        begin();
        Positions{}.swap(positions);
        Indices{}.swap(indices);
        rigid.clear();
    }
    bool append(LLVOAvatar& avatar)
    {
        closed=nullptr;
        if (!on_main_thread() || avatar.isDead() || avatar.isUIAvatar() || work>=1024) return false;
        const auto start=indices.size();
        own=avatar.isSelf() && !avatar.isControlAvatar();
        wearer=!avatar.isControlAvatar();
        const auto body=wearer ? BodyVisibility::read(avatar) : BodyVisibility{};
        // One closed skin for the whole person, the own avatar like all others.
        // The shapes made piece by piece below only fill the moment until the
        // first one is ready, and serve animated objects.
        static LLCachedControl<S32> most(gSavedSettings,"RenderAvatarLampShadowTriangles",9000);
        if (wearer && most>0 && skins.pose(avatar,body,U32(std::clamp<S32>(most,1000,50000)),positions))
        {
            if (skins.surface->triangles.empty()) return false; // nothing on this person casts
            closed=&skins.surface->triangles;
            stamp=skins.stamp;
            ++stats.fitted;
            stats.fittedTriangles+=U32(closed->size()/3);
            return true;
        }
        ++work;
        if (work<=avatarLimit)
        {
            visited=patches=0;
            haveWorld.reset();
            if (avatar.isControlAvatar())
            {
                if (auto* control=dynamic_cast<LLControlAvatar*>(&avatar))
                    linkset(avatar,control->mRootVolp);
            }
            else
            {
                const auto missing=own ? classic.append(avatar,body,positions,indices) : body;
                if (own && indices.size()>start)
                {
                    ++stats.fitted;
                    stats.fittedTriangles+=U32((indices.size()-start)/3);
                }
                // Only substitute a visible section whose reduction failed.
                // Others: every visible section. A system body that an alpha
                // layer or Bakes on Mesh hides casts nothing for anyone.
                // Worn meshes are independently eligible even if every
                // system mesh is hidden or the skeleton cannot be read.
                auto sections=missing.sections();
                if (sections.indices()) limbs.apply(avatar,frame,sections); // nor does a limb whose skin is hidden
                if (!sections.indices()) {}
                else if (appendPerson(avatar,positions,indices,sections)) ++stats.bodies;
                else if (missing.whole()) fallback(avatar);
                if (!own) outfit(avatar);
                else for (const auto& entry:avatar.mAttachmentPoints)
                {
                    const auto* point=entry.second;
                    if (!point || point->getIsHUDAttachment()) continue;
                    for (const auto& root:point->mAttachedObjects)
                    {
                        if (full()) break;
                        linkset(avatar,root.get());
                    }
                    if (full()) { ++stats.deferred; break; }
                }
            }
        }
        else if (body.whole()) fallback(avatar);
        // Never invent a whole wearer for a hidden, deferred or empty part.
        // A successful range must have geometry for the bounds walk.
        if (indices.size()==start)
        {
            ++stats.skipped;
            return false;
        }
        stats.vertices=U32(positions.size());
        stats.triangles=U32(indices.size()/3);
        return true;
    }
};
}
#endif
