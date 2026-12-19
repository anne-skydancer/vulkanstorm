// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llcompositeapi.h"
#include "llcompositeowner.h"
#include "llcompositegpu.h"
#include "llcompositeperson.h"
#include "llcompositeattachment.h"
#include "llviewerjointattachment.h"
#include "llvoavatarself.h"
#include "llcompositesupport.h"
#include "llpointshadowgrid.h"
#include "llshadowdemandmode.h"

// Included once by the display-thread shadow pool. No viewer class layout
// changes, GL calls on asset workers or retained pointers to scene objects.
namespace llcomposite
{
using Box=llprojectorpool::Aabb;
struct Candidate
{
    LLUUID id;
    Box box;
    U32 first=0,count=0;
    bool complete=false,needed=false,wearer=false;
};

// Identical admission at demand time and at the draw. A pending change on
// even an empty neighbouring face retains detailed shading for this lamp.
enum class Gate { Ready, Volume, PendingEmpty, PendingCaster, Tile, Pose, Layer };
template<class Faces, class Tile>
Gate cubeGate(const Faces& faces, const Tile& reference, U32 frame)
{
    for (U32 i=0;i<6;++i)
    {
        const auto* r=faces[i];
        if (!r || !r->volumeValid) return Gate::Volume;
        if (!llpointgrid::readyForPose(*r))
        {
            if (!r->pending) return Gate::Tile;
            return r->holdsAvatar ? Gate::PendingCaster : Gate::PendingEmpty;
        }
        if (llprojectorpool::poseChanged(r->drawnPose,r->curPose) ||
            llprojectorpool::poseChanged(reference.drawnPose,r->drawnPose)) return Gate::Pose;
        if (r->holdsAvatar && r->layerFrame!=frame) return Gate::Layer;
    }
    return Gate::Ready;
}

template<class Faces>
bool touches(const Faces& faces, const Box& box)
{
    for (U32 i=0;i<6;++i) if (intersects(faces[i]->volume,box)) return true;
    return false;
}

inline bool reachesFloor(float height, float range) { return height>.051f && height<range; }

struct Counters
{
    U32 frames=0,planes=0,posed=0,incomplete=0,lamps=0,published=0,box=0,inside=0;
    U32 missing=0,unsupported=0,batches=0;
    U32 ownerMiss=0,supportMiss=0,censusMiss=0,uploadMiss=0,cubeMiss=0,deferred=0,guards=0;
    U32 pointDraws=0,noCube=0,volumeMiss=0,pendingEmpty=0,pendingCaster=0,tileMiss=0,poseMiss=0,layerMiss=0;
    U32 heightMiss=0,noCaster=0,candidates=0,requested=0;
    U32 ownPosed=0,ownIncomplete=0,ownLights=0,ownDeferred=0;
    U64 hits[4]{};
    U64 triangles=0,unknown=0;
    F64 poseMs=0,drawMs=0,frameMs=0;
    void report()
    {
        if (!frames) return;
        LL_INFOS("ProjectorShadows") << "CompositeGroundV1 frames=" << frames << " planes=" << planes
            << " posed=" << posed << " incomplete=" << incomplete << " lamps=" << lamps
            << " published=" << published << " box=" << box << " fullscreen=" << inside
            << " missing=" << missing << " unsupported=" << unsupported
            << " ownerMiss=" << ownerMiss << " supportMiss=" << supportMiss << " censusMiss=" << censusMiss
            << " uploadMiss=" << uploadMiss << " cubeMiss=" << cubeMiss << " deferred=" << deferred
            << " pointDraws=" << pointDraws << " noCube=" << noCube << " volumeMiss=" << volumeMiss
            << " pendingEmpty=" << pendingEmpty << " pendingCaster=" << pendingCaster << " tileMiss=" << tileMiss
            << " poseMiss=" << poseMiss << " layerMiss=" << layerMiss << " heightMiss=" << heightMiss
            << " noCaster=" << noCaster << " candidates=" << candidates << " requested=" << requested
            << " ownPosed=" << ownPosed << " ownIncomplete=" << ownIncomplete
            << " ownLights=" << ownLights << " ownDeferred=" << ownDeferred << " frameMs=" << frameMs
            << " guards=" << guards << " other=" << hits[0] << " uncertain=" << hits[1]
            << " clear=" << hits[2] << " covered=" << hits[3]
            << " batches=" << batches << " triangles=" << triangles << " unknown=" << unknown
            << " poseCpuMs=" << poseMs << " submitCpuMs=" << drawMs << LL_ENDL;
        *this={};
    }
};

// Count one in 64 fragment locations in the real point shader. Poll an
// older batch only after its fence signals. A busy ring simply accumulates
// another frame in the current batch instead of waiting for the GPU.
struct Coverage
{
    struct Slot { GLuint id=0; GLsync pending=nullptr; };
    Slot slot[3]{};
    int current=0;
    GLint saved=0,generic=0;
    GLint64 offset=0,size=0;
    static constexpr GLuint index=7;

    void collect(Counters& meter)
    {
        for (auto& s:slot) if (s.pending)
        {
            const auto ready=glClientWaitSync(s.pending,0,0);
            if (ready!=GL_ALREADY_SIGNALED && ready!=GL_CONDITION_SATISFIED) continue;
            glDeleteSync(s.pending);
            s.pending=nullptr;
            U32 values[4]{};
            glGetNamedBufferSubData(s.id,0,sizeof(values),values);
            for (int i=0;i<4;++i) meter.hits[i]+=values[i];
            const U32 zero[4]{};
            glNamedBufferSubData(s.id,0,sizeof(zero),zero);
        }
    }

    bool begin(Counters& meter)
    {
        collect(meter);
        auto& s=slot[current];
        if (!s.id)
        {
            const U32 zero[4]{};
            glCreateBuffers(1,&s.id);
            glNamedBufferStorage(s.id,sizeof(zero),zero,GL_DYNAMIC_STORAGE_BIT);
            if (!s.id || glGetError()!=GL_NO_ERROR)
            {
                if (s.id) glDeleteBuffers(1,&s.id);
                s.id=0;
                return false;
            }
        }
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
        glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,index,&saved);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,index,&offset);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,index,&size);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER,index,s.id);
        return true;
    }

    void end()
    {
        if (saved && size>0) glBindBufferRange(GL_SHADER_STORAGE_BUFFER,index,saved,GLintptr(offset),GLsizeiptr(size));
        else glBindBufferBase(GL_SHADER_STORAGE_BUFFER,index,saved);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,generic);
        const int next=(current+1)%3;
        if (slot[next].pending) return;
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        slot[current].pending=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
        if (slot[current].pending) current=next;
    }

    void release(Counters& meter)
    {
        collect(meter);
        for (auto& s:slot)
        {
            if (s.pending) glDeleteSync(s.pending);
            if (s.id) glDeleteBuffers(1,&s.id);
            s={};
        }
        current=0;
    }
};

struct Pass
{
    Device gpu;
    Attachments assets;
    Counters meter;
    Coverage coverage;
    GLuint program=0;
    GLint height=-1;
    U32 frame=0;
    bool selected=false,available=false;
    LLVector3 origin;
    float ground=0;
    std::vector<Candidate> people;
    std::vector<Vertex> vertices;
    std::vector<U32> indices;
    std::vector<Part> parts;
    std::vector<Batch> batches;
    std::vector<std::array<float,3>> xyz;
    std::vector<std::array<float,2>> uv;
    GLint saved[4]{},samplers[4]{};

    void release()
    {
        coverage.release(meter);
        meter.report();
        assets.clear();
        people.clear();
        selected=available=false;
        if (gpu.raster || gpu.resolve) gpu.release();
    }

    // Query only the static volume partition. This is a geometric support
    // surface, independent of normal-map detail, foot animation and tilt.
    // Unknown, uneven or moving floors stay on the original lighting path.
    bool support()
    {
        if (!isAgentAvatarValid() || !gAgentAvatarp->getRegion()) return false;
        origin=gAgentAvatarp->getPositionAgent();
        return findFloor(*gAgentAvatarp,origin,ground);
    }

    template<class Faces, class Tile>
    void request(const Faces& faces,const Tile& ref,float heightAboveGround,float range)
    {
        const Gate gate=cubeGate(faces,ref,frame);
        if (gate!=Gate::Ready) ++meter.cubeMiss;
        switch (gate)
        {
            case Gate::Volume: ++meter.volumeMiss; return;
            case Gate::PendingEmpty: ++meter.pendingEmpty; return;
            case Gate::PendingCaster: ++meter.pendingCaster; return;
            case Gate::Tile: ++meter.tileMiss; return;
            case Gate::Pose: ++meter.poseMiss; return;
            case Gate::Layer: ++meter.layerMiss; return;
            case Gate::Ready: break;
        }
        ++meter.lamps;
        if (!reachesFloor(heightAboveGround,range)) { ++meter.heightMiss; return; }
        bool any=false;
        for (auto& c:people)
        {
            if (!touches(faces,c.box)) continue;
            any=true;
            if (!c.needed) { c.needed=true; ++meter.requested; }
        }
        if (!any) ++meter.noCaster;
    }

    bool appendVolume(LLViewerObject* obj)
    {
        if (!obj || obj->isDead() || obj->isHUDAttachment()) return true;
        auto* volume=dynamic_cast<LLVOVolume*>(obj);
        if (!volume) return false;
        // A hidden link has no effect, even while the asset is missing.
        bool visible=false;
        for (S32 i=0;i<volume->getNumTEs();++i)
        {
            const auto* te=volume->getTE(U8(i));
            if (!te) return false;
            const auto* mat=te->getGLTFRenderMaterial();
            if (mat ? solid(*mat) || mat->mBaseColor.mV[3]>0.f : te->getColor().mV[3]>0.f)
            {
                visible=true;
                break;
            }
        }
        if (!visible && volume->getNumTEs()) return true;
        return assets.append(*volume,xyz,indices,uv,parts);
    }

    void pose(Candidate& c,LLVOAvatar& avatar)
    {
        LL_PROFILE_ZONE_SCOPED;
        if (avatar.isControlAvatar() || xyz.size()>2000000) return;
        const size_t base=xyz.size(),start=indices.size();
        if (!appendPerson(avatar,xyz,indices)) return;
        uv.resize(xyz.size());
        c.first=U32(parts.size());
        parts.push_back({U32(start),U32(indices.size()-start),0,.5f,1.f,0});
        bool ok=true;
        for (const auto& entry:avatar.mAttachmentPoints)
        {
            const auto* point=entry.second;
            if (!point || point->getIsHUDAttachment()) continue;
            for (const auto& root:point->mAttachedObjects)
            {
                if (!root || root->isDead()) continue;
                if (!appendVolume(root.get())) ok=false;
                for (const auto& child:root->getChildren())
                    if (!appendVolume(child)) ok=false;
            }
        }
        if (!ok || uv.size()!=xyz.size() || xyz.size()>2000000 || indices.size()>12000000)
        {
            xyz.resize(base);
            uv.resize(base);
            parts.resize(c.first);
            indices.resize(start);
            return;
        }
        // Every vertex in a part has the same material. Reorder only the
        // indices for texture runs. UV and transform owners remain separate.
        vertices.resize(xyz.size());
        for (size_t j=base;j<xyz.size();++j)
        {
            auto pos=xyz[j];
            for (int k=0;k<3;++k) pos[k]-=origin[k];
            vertices[j]={pos,uv[j],0.f,1.f,.5f};
        }
        for (size_t j=c.first;j<parts.size();++j)
        {
            const auto& p=parts[j];
            if (p.mode==3) meter.unknown+=p.count/3;
            if (!p.mode) continue;
            for (U32 k=p.first;k<p.first+p.count;++k)
            {
                auto& v=vertices[indices[k]];
                v.mode=float(p.mode);
                v.alpha=p.alpha;
                v.cutoff=p.cutoff;
            }
        }
        c.count=U32(parts.size())-c.first;
        c.complete=true;
    }

    // Missing geometry never becomes an opaque cuboid. Rasterize the same
    // padded bounds used by the detailed shadow scheduler into the uncertainty
    // channel. Only the affected filter footprints use detailed visibility.
    void guard(Candidate& c)
    {
        for (int k=0;k<3;++k)
            if (!std::isfinite(c.box.lo[k]) || !std::isfinite(c.box.hi[k]) ||
                !(c.box.lo[k]<c.box.hi[k])) return;
        const auto first=U32(vertices.size());
        for (int i=0;i<8;++i)
        {
            std::array<float,3> pos;
            for (int k=0;k<3;++k) pos[k]=((i&(1<<k)) ? c.box.hi[k] : c.box.lo[k])-origin[k];
            vertices.push_back({pos,{},3.f,1.f,.5f});
        }
        c.first=U32(parts.size());
        c.count=1;
        parts.push_back({U32(indices.size()),36,0,.5f,1.f,3});
        for (U32 axis=0;axis<3;++axis)
        {
            const U32 a=1u<<((axis+1)%3), b=1u<<((axis+2)%3);
            for (const U32 o:{0u,1u<<axis})
                for (const U32 j:{0u,a,b,a,b,a+b}) indices.push_back(first+o+j);
        }
        ++meter.guards;
    }

    void pack()
    {
        std::vector<U32> sorted;
        sorted.reserve(indices.size());
        for (const auto& c:people)
        {
            auto start=parts.begin()+c.first;
            std::sort(start,start+c.count,[](const Part& a,const Part& b) { return a.texture<b.texture; });
            for (auto it=start;it!=start+c.count;++it)
            {
                const auto old=indices.begin()+it->first;
                it->first=U32(sorted.size());
                sorted.insert(sorted.end(),old,old+it->count);
            }
        }
        indices.swap(sorted);
        gpu.upload(vertices,indices);
    }

    bool bind(GLuint fixed,GLuint tint)
    {
        if (!coverage.begin(meter)) return false;
        GLint active=0;
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        const GLuint names[]={fixed,tint,llcompositeowner::texture(),gpu.textures[1]};
        for (int i=0;i<4;++i)
        {
            glActiveTexture(GL_TEXTURE0+20+i);
            glGetIntegerv(i==3 ? GL_TEXTURE_BINDING_2D_ARRAY : GL_TEXTURE_BINDING_2D,&saved[i]);
            glGetIntegeri_v(GL_SAMPLER_BINDING,20+i,&samplers[i]);
            glBindSampler(20+i,0);
            glBindTexture(i==3 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D,names[i]);
        }
        glActiveTexture(active);
        selected=true;
        return true;
    }

    void restore()
    {
        if (!selected) return;
        glProgramUniform1f(program,height,0.f);
        coverage.end();
        GLint active=0;
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        for (int i=0;i<4;++i)
        {
            glActiveTexture(GL_TEXTURE0+20+i);
            glBindTexture(i==3 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D,saved[i]);
            glBindSampler(20+i,samplers[i]);
        }
        glActiveTexture(active);
        selected=false;
    }

    template<class Include>
    void publish(const LLVector3& lamp,float range,Include include,bool fullscreen)
    {
        const float h=lamp[2]-ground;
        if (!reachesFloor(h,range)) return;
        const F64 then=LLTimer::getTotalSeconds();
        batches.clear();
        bool any=false,own=false;
        for (const auto& c:people)
        {
            if (!include(c.box)) continue;
            if (!c.needed) { ++meter.unsupported; return; }
            if (c.complete)
            {
                any=true;
                own|=c.wearer;
            }
            else
            {
                // A near-clipped entry surface cannot exclude every ray.
                bool outside=false;
                for (int k=0;k<3;++k)
                    outside|=lamp[k]<c.box.lo[k]-.06f || lamp[k]>c.box.hi[k]+.06f;
                if (!outside || !c.count) { ++meter.unsupported; return; }
            }
            for (U32 j=c.first;j<c.first+c.count;++j)
            {
                const auto& p=parts[j];
                if (!batches.empty() && batches.back().texture==p.texture &&
                    batches.back().first+batches.back().count==p.first) batches.back().count+=p.count;
                else batches.push_back({p.texture,p.first,p.count});
            }
        }
        if (!any || batches.empty()) return;
        for (int k=0;k<3;++k) gpu.data.light[k]=lamp[k]-origin[k];
        gpu.data.light[3]=range;
        gpu.data.plane[0]=ground-origin[2]+.001f;
        gpu.data.plane[1]=.05f;
        {
            LL_PROFILE_GPU_ZONE("composite ground 512x8");
            if (!gpu.draw(batches))
            {
                ++meter.missing;
                LL_WARNS_ONCE("ProjectorShadows") << "Composite draw failed, retaining detailed lamp" << LL_ENDL;
                return;
            }
        }
        glProgramUniform1f(program,height,h);
        ++meter.published;
        if (own) ++meter.ownLights;
        if (fullscreen) ++meter.inside;
        else ++meter.box;
        meter.batches+=U32(batches.size());
        for (const auto& batch:batches) meter.triangles+=batch.count/3;
        meter.drawMs+=(LLTimer::getTotalSeconds()-then)*1000.;
    }
};

inline thread_local Pass pass;

bool enabled()
{
#if LL_WINDOWS
    if (!on_main_thread() || !llshadowdemand::viewer() ||
        gGLManager.mGLVersion<4.59f) return false;
    GLint units=0;
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS,&units);
    return units>=24;
#else
    return false;
#endif
}

bool activate(unsigned program)
{
    pass.program=0;
    pass.height=-1;
    if (!program) return false;
    const char* names[]={"compositeFixed","compositeTint","compositeOwner","avatarMap_0"};
    for (GLint i=0;i<4;++i)
    {
        const GLint location=glGetUniformLocation(program,names[i]);
        GLint unit=-1;
        if (location>=0) glGetUniformiv(program,location,&unit);
        if (unit!=20+i) return false;
    }
    pass.height=glGetUniformLocation(program,"compositeHeight");
    if (pass.height<0) return false;
    glProgramUniform1f(program,pass.height,0.f);
    if (!pass.gpu.raster && !pass.gpu.startup())
    {
        pass.gpu.release();
        LL_WARNS("ProjectorShadows") << "CompositePointV1 device unavailable" << LL_ENDL;
        return false;
    }
    pass.program=program;
    LL_INFOS("ProjectorShadows") << "CompositePointV1 ready 512x512 samples=8 reads=4 version="
        << source::version << LL_ENDL;
    return true;
}

void endLights() { pass.restore(); pass.available=false; }
}
