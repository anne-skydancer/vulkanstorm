// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The closed skin of every person (llproxywrap.h): who needs a new one, what
// goes into it, and its pose of today. One rule for the own avatar and for all
// others (owner, 28 December 2026).
#include "llproxybodysource.h"
#include "llproxywrap.h"
#include "llavatarjoint.h"
#include "llmeshoptimizer.h"
#include "lltimer.h"
#include "llviewerobjectlist.h"
#include "llviewervisualparam.h"
#include "llviewerjointattachment.h"
#include "workqueue.h"

#include <atomic>
#include <bitset>
#include <map>
#include <memory>
#include <vector>

namespace llproxy
{
class Skins
{
    using Matrix=wrap::Matrix;
    // The bones by their number, then the root, then the pieces that hang on
    // one bone as a whole and have a matrix of their own.
    static constexpr U32 rootSlot=LL_CHARACTER_MAX_ANIMATED_JOINTS, rigidSlot=rootSlot+1, slotLimit=4096;
    static constexpr U32 jobLimit=2, objectLimit=1024, keep=600;

    // A piece without bones: a worn object, or a part of the system body.
    // `relative` places it on its bone when the object is gone.
    struct Rigid { LLUUID object; S32 body=-1; S32 bone=-1; Matrix relative{}; };

    // Everything a worker needs, copied on the display thread.
    struct Job
    {
        // `joints` counts all bones of the asset; bind and slot end at the
        // palette's limit, onto which the later ones are clamped.
        struct Piece { std::vector<Matrix> bind; std::vector<U16> slot; size_t joints=1; };
        struct Face { U32 piece=0; std::vector<LLVector4a> points, weights; std::vector<U16> triangles; };
        std::vector<Piece> pieces;
        std::vector<Face> faces;
        wrap::Surface surface; // the system body goes in here directly
        std::vector<Matrix> rest;
        std::vector<Rigid> rigid;
        wrap::Rule rule;
        U64 signature=0;
        U32 triangles=0;
        F64 seconds=0;
        wrap::Surface result;
        std::atomic<bool> done{false};

        void run()
        {
            const F64 start=LLTimer::getTotalSeconds();
            for (const auto& face:faces) add(face);
            result=wrap::person(surface,rest.data(),rule,
                [](std::vector<U32>& out,const std::vector<U32>& in,const std::vector<std::array<float,4>>& at,size_t target,float error) {
                    return size_t(LLMeshOptimizer::simplifyWithin(out.data(),in.data(),in.size(),at[0].data(),at.size(),
                                                                  sizeof(at[0]),target,error));
                });
            faces.clear();
            pieces.clear();
            surface={};
            seconds=LLTimer::getTotalSeconds()-start;
        }

    private:
        void add(const Face& face)
        {
            const auto& piece=pieces[face.piece];
            const U32 first=U32(surface.points.size());
            for (size_t i=0;i<face.points.size();++i)
            {
                llproxymesh::Vertex input;
                if (!face.weights.empty() &&
                    !llproxymesh::mesh_source::unpackInfluences(face.weights[i],piece.joints,input))
                    input.weights={};
                std::array<int,4> order{0,1,2,3};
                std::sort(order.begin(),order.end(),[&](int a,int b) { return input.weights[a]>input.weights[b]; });
                const float* p=face.points[i].getF32ptr();
                wrap::Follow follow;
                for (int k=0;k<4 && input.weights[order[k]]>0.f;++k)
                {
                    const float w=input.weights[order[k]];
                    const auto j=input.joints[order[k]];
                    const auto& m=piece.bind[j];
                    for (int x=0;x<3;++x) follow.at[k][x]=w*(p[0]*m[x]+p[1]*m[4+x]+p[2]*m[8+x]+m[12+x]);
                    follow.at[k][3]=w;
                    follow.bone[k]=piece.slot[j];
                }
                surface.points.push_back(follow);
            }
            for (const U16 v:face.triangles)
                // A vertex without a valid weight has no place: its triangles go.
                surface.triangles.push_back(v<face.points.size() && surface.points[first+v].at[0][3]>0.f ? first+v : ~0u);
        }
    };

    struct Entry
    {
        wrap::Surface skin;
        std::vector<U16> slots;     // the bones in use
        std::vector<Rigid> rigid;
        U64 signature=0, stamp=0;
        U32 triangles=0;            // of the source
        U32 due=0, used=0;
        bool wanting=false;
        std::shared_ptr<Job> job;
    };
    std::map<LLUUID,Entry> entries;
    std::vector<std::shared_ptr<Job>> running;
    std::vector<Matrix> palette;
    LLUUID turn;            // whose turn it is to be copied: the nearest that waits
    LLUUID nearest;
    float nearestDistance=0;
    U64 stamps=0;
    U32 frame=0;

    static U64 mix(U64 hash,U64 value)
    {
        hash=(hash^value)*0x9e3779b97f4a7c15ull;
        return hash^(hash>>29);
    }
    static U64 mix(U64 hash,const LLUUID& id)
    {
        U64 half[2];
        std::memcpy(half,id.mData,sizeof(half));
        return mix(mix(hash,half[0]),half[1]);
    }

    static bool world(LLJoint* joint,Matrix& out)
    {
        LLMatrix4a m;
        if (!llproxymesh::mesh_source::jointWorld(joint,m)) return false;
        std::copy_n(m.getF32ptr(),out.size(),out.begin());
        return std::all_of(out.begin(),out.end(),llproxymesh::meshFinite);
    }

    // m in the space of a bone's matrix: turned, scaled and moved, never sheared.
    static Matrix within(const Matrix& m,const Matrix& bone)
    {
        Matrix out{};
        for (int row=0;row<4;++row)
            for (int k=0;k<3;++k)
            {
                float dot=0,length=0;
                for (int x=0;x<3;++x)
                {
                    dot+=(m[4*row+x]-(row==3 ? bone[12+x] : 0.f))*bone[4*k+x];
                    length+=bone[4*k+x]*bone[4*k+x];
                }
                out[4*row+k]=length>0.f ? dot/length : 0.f;
            }
        out[15]=1.f;
        return out;
    }
    static Matrix times(const Matrix& a,const Matrix& b)
    {
        Matrix out{};
        for (int row=0;row<4;++row)
            for (int x=0;x<4;++x)
                for (int k=0;k<4;++k) out[4*row+x]+=a[4*row+k]*b[4*k+x];
        return out;
    }

    // Where the bones are when nothing moves: their offsets and sizes without
    // their turns. Legs, arms and torso are apart there, so that what only
    // touches in a pose is not joined. Volumes and attachment points keep the
    // turn they were made with.
    class Rest
    {
        struct Place { LLVector3 position, scale; LLQuaternion rotation; };
        std::map<const LLJoint*,Place> known;
        const Place& find(LLJoint* joint)
        {
            if (auto it=known.find(joint);it!=known.end()) return it->second;
            Place place;
            place.scale=joint->getScale();
            const bool turned=dynamic_cast<LLAvatarJointCollisionVolume*>(joint) || dynamic_cast<LLViewerJointAttachment*>(joint) ||
                              dynamic_cast<LLAvatarJointMesh*>(joint);
            if (turned) place.rotation=joint->getRotation();
            if (auto* parent=joint->getParent())
            {
                const Place& from=find(parent);
                LLVector3 offset=joint->getPosition();
                offset.scaleVec(from.scale);
                place.position=from.position+offset*from.rotation;
                place.rotation=place.rotation*from.rotation;
            }
            return known.emplace(joint,place).first->second;
        }
    public:
        Matrix matrix(LLJoint* joint)
        {
            const Place& place=find(joint);
            LLMatrix4 m;
            m.initAll(place.scale,place.rotation,place.position);
            Matrix out;
            std::copy_n(&m.mMatrix[0][0],out.size(),out.begin());
            return out;
        }
    };

    static LLJoint* bone(LLVOAvatar& avatar,U32 slot)
    {
        return slot==rootSlot ? avatar.getRootJoint() : avatar.getJoint(S32(slot));
    }
    static S32 number(LLVOAvatar& avatar,LLJoint* joint)
    {
        if (!joint) return -1;
        if (joint==avatar.getRootJoint()) return S32(rootSlot);
        const S32 n=joint->getJointNum();
        return n>=0 && U32(n)<rootSlot && avatar.getJoint(n)==joint ? n : -1;
    }

    // What a person wears, as far as it casts: its signature, and with a job
    // also its contents. The conditions are those of Geometry::volume().
    struct Look { U64 signature=1; U32 triangles=0, objects=0; };

    static bool addRigid(LLVOAvatar& avatar,Job& job,const Rigid& from,const Matrix& now,U32& slot)
    {
        if (rigidSlot+job.rigid.size()>=slotLimit) return false;
        auto* joint=bone(avatar,U32(from.bone));
        Matrix parent;
        if (!joint || !world(joint,parent)) return false;
        slot=rigidSlot+U32(job.rigid.size());
        job.rigid.push_back(from);
        job.rigid.back().relative=within(now,parent);
        return true;
    }

    static void object(LLVOAvatar& avatar,LLViewerObject* obj,const LLViewerObject* root,S32 point,Look& look,Job* job)
    {
        auto* v=dynamic_cast<LLVOVolume*>(obj);
        if (!v || v->isDead() || v->isHUDAttachment() || v->mGLTFAsset || v->isFlexibleFast() || v->isNoLOD() ||
            !v->isMesh() || !wornLampPart<LLViewerObject>(v,root)) return;
        const auto* d=v->mDrawable.get();
        const auto* mesh=v->getVolume();
        const auto* binding=v->getSkinInfo();
        if (!d || d->isDead() || d->isNew() || !mesh || !mesh->isMeshAssetLoaded() ||
            d->isState(LLDrawable::INVISIBLE | LLDrawable::FORCE_INVISIBLE) ||
            bool(d->isState(LLDrawable::RIGGED))!=bool(binding) || v->lacksSkin()) return;
        const auto& asset=mesh->getParams().getSculptID();
        if (binding && ((!v->mIsLocalMesh && !mesh->isUnique() && binding->mMeshID!=asset) ||
                        !binding->mJointNumsInitialized || binding->mJointNums.empty() ||
                        binding->mInvBindMatrix.size()<binding->mJointNums.size())) return;
        const S32 count=mesh->getNumVolumeFaces();
        if (count<=0 || count>d->getNumFaces() || count>v->getNumTEs()) return;

        U32 piece=0, faces=0;
        bool begun=false;
        for (S32 i=0;i<count;++i)
        {
            const auto* face=d->getFace(i);
            const auto* te=v->getTE(U8(i));
            if (!face || !te || face->getTEOffset()!=i || !faceVisible(*te)) continue;
            // Seen or not decides, never the geometry: a lower LOD can lack a face.
            faces|=i<32 ? 1u<<i : 1u<<31;
            const auto& f=mesh->getVolumeFace(i);
            if (f.mNumVertices<3 || f.mNumVertices>65536 || f.mNumIndices<3 || f.mNumIndices%3 || f.mNumIndices>393216 ||
                !f.mIndices || !f.mPositions ||
                (binding && (!f.mWeights || face->mAvatar!=&avatar || face->mSkinInfo.get()!=binding))) continue;
            look.triangles+=U32(f.mNumIndices/3);
            if (!job) continue;
            if (!begun)
            {
                begun=true;
                piece=U32(job->pieces.size());
                Job::Piece made;
                if (binding)
                {
                    const size_t joints=std::min<size_t>(binding->mJointNums.size(),LL_MAX_JOINTS_PER_MESH_OBJECT);
                    made.joints=binding->mJointNames.size();
                    for (size_t j=0;j<joints;++j)
                    {
                        LLMatrix4a m;
                        matMulUnsafe(binding->mBindShapeMatrix,binding->mInvBindMatrix[j],m);
                        std::copy_n(m.getF32ptr(),16,made.bind.emplace_back().begin());
                        const S32 n=binding->mJointNums[j];
                        made.slot.push_back(U16(n>=0 && U32(n)<rootSlot && avatar.getJoint(n) ? U32(n) : rootSlot));
                    }
                }
                else
                {
                    std::vector<llproxymesh::Matrix> now;
                    U32 slot=0;
                    if (!llproxymesh::mesh_source::rigidTransform(*v,*d,now) ||
                        !addRigid(avatar,*job,{v->getID(),-1,point,{}},now[0],slot))
                    {   // without a place it is left out; the signature stays that of the outfit
                        job=nullptr;
                        continue;
                    }
                    made.bind.push_back({1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1});
                    made.slot.push_back(U16(slot));
                }
                job->pieces.push_back(std::move(made));
            }
            auto& copy=job->faces.emplace_back();
            copy.piece=piece;
            copy.points.assign(f.mPositions,f.mPositions+f.mNumVertices);
            if (binding) copy.weights.assign(f.mWeights,f.mWeights+f.mNumVertices);
            copy.triangles.assign(f.mIndices,f.mIndices+f.mNumIndices);
        }
        if (faces) look.signature=mix(mix(mix(look.signature,v->getID()),asset),faces);
    }

    // The sliders of the body shape and the system clothes. Not the points of
    // the mesh: blinking and body physics move those all the time.
    static U64 shape(LLVOAvatar& avatar)
    {
        U64 hash=1;
        for (auto* param=avatar.getFirstVisualParam();param;param=avatar.getNextVisualParam())
        {
            if (param->getGroup()!=VISUAL_PARAM_GROUP_TWEAKABLE ||
                static_cast<LLViewerVisualParam*>(param)->getWearableType()==LLWearableType::WT_PHYSICS) continue;
            const float weight=param->getWeight();
            U32 bits;
            std::memcpy(&bits,&weight,sizeof(bits));
            hash=mix(hash,U64(bits)<<1|U64(param->isAnimating()));
        }
        return hash;
    }

    // The parts of the system body that are shown, without what an alpha layer
    // hides of them.
    static void body(LLVOAvatar& avatar,const BodyVisibility& visible,Look& look,Job* job)
    {
        using namespace LLAvatarAppearanceDefines;
        bool shaped=false;
        for (int id=0;id<MESH_ID_NUM_INDICES;++id)
        {
            if (!visible.has(EMeshIndex(id))) continue;
            auto* joint=bodyMesh(avatar,EMeshIndex(id));
            auto* mesh=joint && joint->isMeshVisible() ? joint->getMesh() : nullptr;
            const U32 nv=mesh ? mesh->getNumVertices() : 0;
            const S32 nf=mesh ? mesh->getNumFaces() : 0;
            if (!nv || nv>65536 || nf<=0 || nf>131072 || !mesh->getFaces() || !mesh->getCoords() || !mesh->getTexCoords() ||
                (mesh->hasWeights() && !mesh->getWeights())) continue;
            const auto* image=joint->activeTextureImage();
            look.signature=mix(mix(look.signature,U64(id)+1),SkinName(image).name);
            look.triangles+=U32(nf);
            if (!shaped)
            {
                shaped=true;
                look.signature=mix(look.signature,shape(avatar));
            }
            if (!job) continue;

            std::vector<llproxymesh::body_source::Bone> bones;
            std::vector<U16> slots;
            if (!llproxymesh::body_source::bones(*joint,*mesh,bones)) continue;
            bool known=true;
            for (const auto& from:bones)
            {
                U32 slot=0;
                if (const S32 n=number(avatar,from.joint);n>=0) slot=U32(n);
                else
                {   // the eyes hang on a joint of their own
                    Matrix now;
                    const S32 parent=number(avatar,from.joint->getParent());
                    known=known && parent>=0 && world(from.joint,now) && addRigid(avatar,*job,{LLUUID::null,id,parent,{}},now,slot);
                }
                slots.push_back(U16(slot));
            }
            if (!known) continue;
            const U32 first=U32(job->surface.points.size());
            for (U32 i=0;i<nv;++i)
            {
                // Classic packed weights interpolate two consecutive joints.
                const float packed=mesh->hasWeights() ? mesh->getWeights()[i] : 0.f;
                const U32 a=packed>=0.f && packed<float(bones.size()) ? U32(packed) : 0;
                const float t=a+1<bones.size() ? packed-float(a) : 0.f;
                const bool second=t>.5f;
                const float* p=mesh->getCoords()[i].getF32ptr();
                wrap::Follow follow;
                for (int k=0;k<2;++k)
                {
                    const bool other=second!=(k==1);
                    const float w=other ? t : 1.f-t;
                    if (!(w>0.f)) break;
                    const auto& pivot=bones[a+other].pivot;
                    for (int x=0;x<3;++x) follow.at[k][x]=w*(p[x]+pivot.mV[x]);
                    follow.at[k][3]=w;
                    follow.bone[k]=slots[a+other];
                }
                job->surface.points.push_back(follow);
            }
            const auto* uv=mesh->getTexCoords();
            const auto shown=[&](const LLVector2& at) { return !image || image->getMask(at); };
            for (S32 i=0;i<nf;++i)
            {
                const auto& face=mesh->getFaces()[i];
                if (face[0]<0 || face[1]<0 || face[2]<0 || U32(face[0])>=nv || U32(face[1])>=nv || U32(face[2])>=nv ||
                    hiddenTriangle(shown,uv[face[0]],uv[face[1]],uv[face[2]])) continue;
                for (const S32 v:face) job->surface.triangles.push_back(first+U32(v));
            }
        }
    }

    static Look person(LLVOAvatar& avatar,const BodyVisibility& visible,const wrap::Rule& rule,Job* job)
    {
        Look look;
        look.signature=mix(look.signature,rule.most);
        body(avatar,visible,look,job);
        for (const auto& entry:avatar.mAttachmentPoints)
        {
            auto* point=entry.second;
            if (!point || point->getIsHUDAttachment()) continue;
            const S32 bone=number(avatar,point);
            for (const auto& root:point->mAttachedObjects)
            {
                if (!root || root->isDead() || ++look.objects>objectLimit) continue;
                object(avatar,root.get(),root.get(),bone,look,job);
                for (const auto& child:root->getChildren())
                    if (++look.objects<=objectLimit) object(avatar,child.get(),root.get(),bone,look,job);
            }
        }
        return look;
    }

    void start(LLVOAvatar& avatar,const BodyVisibility& visible,const wrap::Rule& rule,Entry& entry)
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy skin copy");
        auto job=std::make_shared<Job>();
        job->rule=rule;
        const Look look=person(avatar,visible,rule,job.get());
        entry.wanting=false;
        if (job->faces.empty() && job->surface.triangles.empty())
        {   // nothing casts: that is a valid skin too
            entry.skin={};
            entry.slots.clear();
            entry.rigid.clear();
            entry.signature=look.signature;
            entry.triangles=look.triangles;
            entry.stamp=++stamps;
            return;
        }
        job->signature=look.signature;
        job->triangles=look.triangles;
        Rest rest;
        job->rest.assign(rigidSlot+job->rigid.size(),{});
        for (U32 slot=0;slot<rigidSlot;++slot)
            if (auto* joint=bone(avatar,slot)) job->rest[slot]=rest.matrix(joint);
        for (size_t i=0;i<job->rigid.size();++i)
            job->rest[rigidSlot+i]=times(job->rigid[i].relative,job->rest[job->rigid[i].bone]);
        auto queue=LL::WorkQueue::getInstance("General");
        const auto work=[job]
        {
            LL_PROFILE_ZONE_NAMED("proxy skin");
            try { job->run(); }
            catch (const std::exception&) { job->result={}; }
            job->done.store(true,std::memory_order_release);
        };
        if (!queue || !queue->post(work)) return; // only while the viewer closes
        entry.job=job;
        running.push_back(std::move(job));
    }

    void finish(Entry& entry)
    {
        auto job=std::move(entry.job);
        entry.job.reset();
        entry.signature=job->signature; // also when it failed: not again until something changes
        entry.triangles=job->triangles;
        LL_DEBUGS("LampSkin") << "lamp shadow skin: " << job->triangles << " triangles to " << job->result.triangles.size()/3
            << ", " << job->result.points.size() << " points, " << job->seconds*1000. << " ms" << LL_ENDL;
        if (job->result.triangles.empty()) return;
        entry.skin=std::move(job->result);
        entry.rigid=std::move(job->rigid);
        std::bitset<slotLimit> seen;
        for (const auto& point:entry.skin.points)
            for (int k=0;k<4 && point.at[k][3]>0.f;++k) seen.set(point.bone[k]);
        entry.slots.clear();
        for (U32 slot=0;slot<slotLimit;++slot) if (seen[slot]) entry.slots.push_back(U16(slot));
        entry.stamp=++stamps;
    }

    // Today's matrix of a piece without bones.
    bool today(LLVOAvatar& avatar,const Rigid& piece,Matrix& out) const
    {
        if (piece.body>=0)
        {
            auto* joint=bodyMesh(avatar,LLAvatarAppearanceDefines::EMeshIndex(piece.body));
            if (joint && world(joint,out)) return true;
        }
        else if (auto* object=dynamic_cast<LLVOVolume*>(gObjectList.findObject(piece.object)))
        {
            const auto* drawable=object->mDrawable.get();
            std::vector<llproxymesh::Matrix> now;
            if (!object->isDead() && drawable && !drawable->isDead() && object->getAvatar()==&avatar &&
                llproxymesh::mesh_source::rigidTransform(*object,*drawable,now))
            {
                out=now[0];
                return true;
            }
        }
        // It is gone, and the new skin is not ready: it stays on its bone.
        Matrix parent;
        if (!world(bone(avatar,U32(piece.bone)),parent)) return false;
        out=times(piece.relative,parent);
        return true;
    }

public:
    // What the last successful pose() used, until the next begin().
    const wrap::Surface* surface=nullptr;
    U64 stamp=0;

    void begin(U32 now)
    {
        frame=now;
        std::erase_if(running,[](const auto& job) { return job->done.load(std::memory_order_acquire); });
        turn=nearest;
        nearest.setNull();
        if (!(frame%64u)) std::erase_if(entries,[&](const auto& pair) { return frame-pair.second.used>keep; });
    }
    void clear()
    {
        entries.clear();
        running.clear();
        surface=nullptr;
    }

    // Adds the person's places in the world. False without a skin yet: the
    // caller then uses the shapes made piece by piece.
    template<class Positions>
    bool pose(LLVOAvatar& avatar,const BodyVisibility& visible,U32 most,Positions& positions)
    {
        surface=nullptr;
        if (avatar.isControlAvatar() || avatar.isUIAvatar() || avatar.mIsDummy || !avatar.isBuilt() ||
            !avatar.mJellyAnims.empty() || !avatar.getRootJoint()) return false;
        wrap::Rule rule;
        rule.error*=float(rule.most)/float(most); // fewer triangles, a less exact surface
        rule.most=most;
        const auto [it,fresh]=entries.try_emplace(avatar.getID());
        Entry& entry=it->second;
        entry.used=frame;
        if (entry.job && entry.job->done.load(std::memory_order_acquire)) finish(entry);
        if (fresh || frame>=entry.due)
        {
            LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy skin look");
            const Look look=person(avatar,visible,rule,nullptr);
            // Again when the outfit changed, or when it arrived in more detail.
            entry.wanting=look.signature!=entry.signature || look.triangles>entry.triangles+entry.triangles/2;
            entry.due=nextPlan(frame,avatar.getID().mData[UUID_BYTES-1]);
        }
        if (entry.wanting && !entry.job)
        {
            if (turn==avatar.getID() && running.size()<jobLimit) start(avatar,visible,rule,entry);
            else
            {
                const float distance=avatar.isSelf() ? -1.f : dist_vec_squared(avatar.getPositionAgent(),LLViewerCamera::getInstance()->getOrigin());
                if (nearest.isNull() || distance<nearestDistance)
                {
                    nearest=avatar.getID();
                    nearestDistance=distance;
                }
            }
        }
        if (!entry.stamp) return false;

        palette.resize(rigidSlot+entry.rigid.size());
        for (const U16 slot:entry.slots)
            if (slot<rigidSlot ? !world(bone(avatar,slot),palette[slot])
                               : !today(avatar,entry.rigid[slot-rigidSlot],palette[slot])) return false;
        const auto first=positions.size();
        positions.resize(first+entry.skin.points.size());
        wrap::place(entry.skin.points.data(),entry.skin.points.size(),palette.data(),positions.data()+first);
        surface=&entry.skin;
        stamp=entry.stamp;
        return true;
    }
};
}
