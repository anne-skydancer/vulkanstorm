// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <optional>
#include <cstdio>
#include "llproxyapi.h"
#include "llproxygeometry.h"
#include "llcompositegpu.h"
#include "../../experiments/llrender/proof/generated/proxy_caster.inl"

namespace llproxy
{
constexpr int pitch=544, halfInterior=256, unit=23;

struct View
{
    LLVector3 origin,right,up,front;
    float nearZ,farZ,tanX,tanY;
};

struct Range
{
    Point center{},extent{};
    GLsizei count;
    const void* offset;
    bool own;
};

// Union of the current lamp's posed bounds. Only this region plus the
// complete cubic footprint is resolved. No uninitialised border is read.
struct Rect
{
    int x0=pitch,y0=pitch,x1=0,y1=0;
    bool include(const Range& obj,const View& v)
    {
        const auto span=[&](const LLVector3& axis,float& a,float& b) {
            float c=0.f,e=0.f;
            for (int i=0;i<3;i++)
            {
                c+=(obj.center[i]-v.origin[i])*axis[i];
                e+=obj.extent[i]*std::abs(axis[i]);
            }
            a=c-e; b=c+e;
        };
        float a,b;
        span(v.front,a,b);
        a=std::max(a,v.nearZ);
        b=std::min(b,v.farZ);
        if (b<a) return false;
        const auto project=[&](const LLVector3& axis,float tangent,int& lo,int& hi) {
            float l,h;
            span(axis,l,h);
            const float scale=halfInterior/tangent;
            const float low=pitch*.5f+scale*l/(l<0.f ? a : b);
            const float high=pitch*.5f+scale*h/(h>0.f ? a : b);
            if (low>=pitch || high<=0.f) return false;
            lo=int(std::max(0.f,low));
            hi=int(std::min(float(pitch),high+1.f));
            return true;
        };
        int l,r,d,u;
        if (!project(v.right,v.tanX,l,r) || !project(v.up,v.tanY,d,u)) return false;
        x0=std::min(x0,l); x1=std::max(x1,r);
        y0=std::min(y0,d); y1=std::max(y1,u);
        return true;
    }

    std::array<GLint,4> padded(int n) const
    {
        return {std::max(0,x0-n),std::max(0,y0-n),std::min(pitch,x1+n),std::min(pitch,y1+n)};
    }
};

struct ScopedState
{
    llcomposite::GLState shared;
    GLint func,box[4];
    GLboolean write,polygon;
    GLdouble depth[2];
    ScopedState()
    {
        glGetIntegerv(GL_DEPTH_FUNC,&func);
        glGetBooleanv(GL_DEPTH_WRITEMASK,&write);
        glGetDoublev(GL_DEPTH_RANGE,depth);
        glGetIntegerv(GL_SCISSOR_BOX,box);
        polygon=glIsEnabled(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDepthRange(0.,1.);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glEnable(GL_SCISSOR_TEST);
        glDisablei(GL_BLEND,0);
        glViewport(0,0,pitch,pitch);
        glBindSampler(12,0);
    }
    ~ScopedState()
    {
        if (polygon) glEnable(GL_POLYGON_OFFSET_FILL);
        glDepthRange(depth[0],depth[1]);
        glDepthFunc(func);
        glDepthMask(write);
        glScissor(box[0],box[1],box[2],box[3]);
    }
};

struct Device
{
    GLuint caster=0,resolve=0,depth=0,output=0,ms=0,faces[6]{},vao[2]{},buffers[3]{};
    bool init()
    {
        GLint samples=0,units=0;
        glGetIntegerv(GL_MAX_DEPTH_TEXTURE_SAMPLES,&samples);
        glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS,&units);
        if (samples<8 || units<=unit) return false;
        caster=llcomposite::Device::link(source::cast,source::depth);
        resolve=llcomposite::Device::link(source::screen,source::resolve);
        if (!caster || !resolve) return false;
        glCreateTextures(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,1,&depth);
        glTextureStorage3DMultisample(depth,8,GL_DEPTH_COMPONENT32F,pitch,pitch,1,GL_TRUE);
        glCreateFramebuffers(1,&ms);
        glNamedFramebufferTextureLayer(ms,GL_DEPTH_ATTACHMENT,depth,0,0);
        glNamedFramebufferDrawBuffer(ms,GL_NONE);
        glNamedFramebufferReadBuffer(ms,GL_NONE);
        if (glCheckNamedFramebufferStatus(ms,GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) return false;
        glCreateTextures(GL_TEXTURE_2D_ARRAY,1,&output);
        glTextureStorage3D(output,1,GL_R32UI,pitch,pitch,6);
        glTextureParameteri(output,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTextureParameteri(output,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTextureParameteri(output,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTextureParameteri(output,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glCreateFramebuffers(6,faces);
        for (int i=0;i<6;i++)
        {
            glNamedFramebufferTextureLayer(faces[i],GL_COLOR_ATTACHMENT0,output,0,i);
            if (glCheckNamedFramebufferStatus(faces[i],GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) return false;
        }
        glCreateBuffers(3,buffers);
        glCreateVertexArrays(2,vao);
        glVertexArrayVertexBuffer(vao[0],0,buffers[0],0,sizeof(Point));
        glVertexArrayElementBuffer(vao[0],buffers[1]);
        glEnableVertexArrayAttrib(vao[0],0);
        glVertexArrayAttribFormat(vao[0],0,3,GL_FLOAT,GL_FALSE,0);
        glVertexArrayAttribBinding(vao[0],0,0);
        return true;
    }
    void upload(const Positions& positions,const Indices& indices) const
    {
        glNamedBufferData(buffers[0],positions.size()*sizeof(Point),positions.data(),GL_STREAM_DRAW);
        glNamedBufferData(buffers[1],indices.size()*sizeof(Index),indices.data(),GL_STREAM_DRAW);
    }

    U32 draw(const View& v,int layer,const Rect& rect,GLsizei n,const GLsizei* counts,const void* const* offsets) const
    {
        const auto area=rect.padded(6);
        const int w=area[2]-area[0],h=area[3]-area[1];
        glScissor(area[0],area[1],w,h);
        constexpr float zoom=float(halfInterior*2)/pitch;
        const float settings[4][4]={
            {v.origin[0],v.origin[1],v.origin[2],v.nearZ},
            {v.right[0],v.right[1],v.right[2],zoom/v.tanX},
            {v.up[0],v.up[1],v.up[2],zoom/v.tanY},
            {v.front[0],v.front[1],v.front[2],v.farZ}
        };
        glNamedBufferData(buffers[2],sizeof(settings),settings,GL_STREAM_DRAW);
        glBindBufferBase(GL_UNIFORM_BUFFER,0,buffers[2]);
        glEnable(GL_DEPTH_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,ms);
        const float one=1.f;
        glClearBufferfv(GL_DEPTH,0,&one);
        glUseProgram(caster);
        glBindVertexArray(vao[0]);
        glMultiDrawElements(GL_TRIANGLES,counts,GL_UNSIGNED_INT,offsets,n);
        glDisable(GL_DEPTH_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,faces[layer]);
        glBindTextureUnit(12,depth);
        glUseProgram(resolve);
        glBindVertexArray(vao[1]);
        glDrawArrays(GL_TRIANGLES,0,3);
        return U32(w*h);
    }

    // One sentinel at allocation only. No fence or readback in a frame.
    bool check() const
    {
        ScopedState state;
        upload({{-.5f,-.5f,-2.f},{.5f,-.5f,-2.f},{0.f,.5f,-2.f}},{0,1,2});
        View v{{0,0,0},{1,0,0},{0,1,0},{0,0,-1},.05f,10.f,1,1};
        const GLsizei count=3;
        const void* offset=nullptr;
        draw(v,5,{200,200,344,344},1,&count,&offset);
        U32 value=0;
        glGetTextureSubImage(output,0,272,272,5,1,1,1,GL_RED_INTEGER,GL_UNSIGNED_INT,sizeof(value),&value);
        return (value>>24)==8 && std::abs(int(value&4095)-819)<=1 && glGetError()==GL_NO_ERROR;
    }
    void release()
    {
        if (caster) glDeleteProgram(caster);
        if (resolve) glDeleteProgram(resolve);
        glDeleteTextures(1,&depth);
        glDeleteTextures(1,&output);
        glDeleteFramebuffers(1,&ms);
        glDeleteFramebuffers(6,faces);
        glDeleteBuffers(3,buffers);
        glDeleteVertexArrays(2,vao);
        *this={};
    }
};

struct Pass
{
    Geometry model;
    Device gpu;
    std::vector<Range> ranges;
    std::vector<GLsizei> counts;
    std::vector<const void*> offsets;
    U32 frame=0;
    bool bound=false,available=false;
    GLint savedTex=0,savedSampler=0;
    struct
    {
        U32 frames=0,bodies=0,parts=0,shells=0,skipped=0,deferred=0,hits=0,builds=0;
        U32 prepared=0,lights=0,faces=0,own=0,misses=0;
        U32 fitted=0,fittedTriangles=0;
        U32 self=0,visibleMask=0,classicMask=0,substituteMask=0,wornFaces=0,hiddenFaces=0,unfittedFaces=0,emptySelf=0;
        U32 transparentMask=0,unverifiedMask=0;
        U64 submitted=0,pixels=0;
        double poseMs=0,drawMs=0;
    } meter;

#if LL_WINDOWS && !defined(LLPROXY_GEOMETRY_FIXTURE)
    // Explicit, local, one-shot diagnostic on the display thread. Never
    // export other avatars, creator geometry, texture IDs or skin data.
    bool captureChecked=false;
    double captureAt=0;
    void captureWearer(size_t first,size_t base,double now)
    {
        if (!captureChecked)
        {
            captureChecked=true;
            size_t length=0;
            if (!_wgetenv_s(&length,nullptr,0,L"VKSTORM_TEST_WEARER") && length>1 && length<=1024)
                captureAt=now+30.;
        }
        if (!captureAt || now<captureAt) return;
        captureAt=0;
        wchar_t path[1024]{};
        size_t length=0;
        if (_wgetenv_s(&length,path,std::size(path),L"VKSTORM_TEST_WEARER") || length<=1) return;
        const auto& s=model.stats;
        const auto nv=model.positions.size()-first,ni=model.indices.size()-base;
        if (s.self!=1 || !nv || !ni || nv>524288 || ni>524288 || s.bodyIndices>ni) return;
        for (auto i=base;i<model.indices.size();++i)
            if (model.indices[i]<first || model.indices[i]>=model.positions.size()) return;
        static_assert(sizeof(Point)==12 && sizeof(Index)==4);
        const U32 header[]={0x3143354du,U32(nv),U32(ni),s.bodyIndices,U32(first),s.visibleMask,
            s.transparentMask,s.unverifiedMask,s.classicMask,s.substituteMask,s.wornFaces,s.unfittedFaces};
        std::FILE* out=nullptr;
        if (_wfopen_s(&out,path,L"wbx") || !out) return;
        const bool ok=std::fwrite(header,sizeof(header),1,out)==1 &&
            std::fwrite(model.positions.data()+first,sizeof(Point),nv,out)==nv &&
            std::fwrite(model.indices.data()+base,sizeof(Index),ni,out)==ni;
        const int closed=std::fclose(out);
        LL_INFOS("ProjectorShadows") << "M5 wearer capture saved=" << int(ok && !closed)
            << " triangles=" << ni/3 << " body=" << s.bodyIndices/3 << LL_ENDL;
    }
#endif

    bool startup()
    {
        if (gpu.caster) return true;
        if (gpu.init() && gpu.check()) return true;
        gpu.release();
        return false;
    }
    void bind()
    {
        if (bound) return;
        GLint active=0;
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        glActiveTexture(GL_TEXTURE0+unit);
        glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY,&savedTex);
        glGetIntegeri_v(GL_SAMPLER_BINDING,unit,&savedSampler);
        glBindTexture(GL_TEXTURE_2D_ARRAY,gpu.output);
        glBindSampler(unit,0);
        glActiveTexture(active);
        bound=true;
    }
    void restore()
    {
        if (!bound) return;
        GLint active=0;
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        glActiveTexture(GL_TEXTURE0+unit);
        glBindTexture(GL_TEXTURE_2D_ARRAY,savedTex);
        glBindSampler(unit,savedSampler);
        glActiveTexture(active);
        bound=false;
    }
    void release()
    {
        restore();
        available=false;
        if (gpu.caster) gpu.release();
        model.clear();
        ranges.clear();
        meter={};
    }
    template<typename Casters>
    void prepare(U32 now,const Casters& casters)
    {
        if (!gpu.caster || (available && frame==now)) return;
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy pose and upload");
        if (meter.frames>=64)
        {
            LL_INFOS("ProjectorShadows") << "ProxyCasterV1 frames=" << meter.frames
                << " bodies=" << meter.bodies << " parts=" << meter.parts << " shells=" << meter.shells
                << " skipped=" << meter.skipped << " deferred=" << meter.deferred
                << " builds=" << meter.builds << " hits=" << meter.hits << " prepared=" << meter.prepared
                << " fitted=" << meter.fitted << " fittedTriangles=" << meter.fittedTriangles
                << " lights=" << meter.lights << " faces=" << meter.faces << " ownFaces=" << meter.own
                << " submitted=" << meter.submitted << " pixels=" << meter.pixels << " misses=" << meter.misses
                << " poseMs=" << meter.poseMs << " drawMs=" << meter.drawMs
                << " self=" << meter.self << " visibleMask=" << meter.visibleMask << " classicMask=" << meter.classicMask
                << " substituteMask=" << meter.substituteMask << " wornFaces=" << meter.wornFaces
                << " hiddenFaces=" << meter.hiddenFaces << " unfittedFaces=" << meter.unfittedFaces
                << " emptySelf=" << meter.emptySelf << " transparentMask=" << meter.transparentMask
                << " unverifiedMask=" << meter.unverifiedMask << LL_ENDL;
            meter={};
        }
        ++meter.frames;
        const double start=LLTimer::getTotalSeconds();
        model.begin();
        ranges.clear();
        // Own body and worn pieces have first access to cold cache work.
        for (bool own:{true,false})
        for (const auto& c:casters)
        {
            if (own!=c.own) continue;
            const size_t first=model.positions.size(),base=model.indices.size();
            if (own)
            {
                LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy wearer geometry");
                if (!model.append(*c.avatar)) continue;
#if LL_WINDOWS && !defined(LLPROXY_GEOMETRY_FIXTURE)
                if (c.avatar->isSelf()) captureWearer(first,base,start);
#endif
            }
            else
            {
                LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy crowd geometry");
                if (!model.append(*c.avatar)) continue;
            }
            LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy range bounds");
            Point lo=model.positions[first],hi=lo;
            for (size_t j=first+1;j<model.positions.size();j++)
            for (int k=0;k<3;k++)
            {
                lo[k]=std::min(lo[k],model.positions[j][k]);
                hi[k]=std::max(hi[k],model.positions[j][k]);
            }
            Range& range=ranges.emplace_back();
            for (int k=0;k<3;k++)
            {
                range.center[k]=(lo[k]+hi[k])*.5f;
                range.extent[k]=(hi[k]-lo[k])*.5f+.002f;
            }
            range.count=GLsizei(model.indices.size()-base);
            range.offset=reinterpret_cast<const void*>(base*sizeof(Index));
            range.own=own;
        }
        if (!ranges.empty())
        {
            LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy geometry upload");
            gpu.upload(model.positions,model.indices);
        }
        const auto& s=model.stats;
        meter.bodies+=s.bodies; meter.parts+=s.parts; meter.shells+=s.fallbacks;
        meter.skipped+=s.skipped; meter.deferred+=s.deferred;
        meter.builds+=s.builds; meter.hits+=s.hits;
        meter.prepared+=s.triangles;
        meter.fitted+=s.fitted; meter.fittedTriangles+=s.fittedTriangles;
        meter.self+=s.self; meter.visibleMask|=s.visibleMask;
        meter.transparentMask|=s.transparentMask; meter.unverifiedMask|=s.unverifiedMask;
        meter.classicMask|=s.classicMask; meter.substituteMask|=s.substituteMask;
        meter.wornFaces+=s.wornFaces; meter.hiddenFaces+=s.hiddenFaces;
        meter.unfittedFaces+=s.unfittedFaces; meter.emptySelf+=s.emptySelf;
        frame=now;
        available=true;
        meter.poseMs+=(LLTimer::getTotalSeconds()-start)*1000.;
    }

    // Consume this scratch result immediately in the following light draw.
    // Disable the previous publication even when this light has no atlas tile.
    void reset(GLuint program) const
    {
        glProgramUniform1f(program,glGetUniformLocation(program,"proxyFar"),0.f);
    }
    void publish(GLuint program,const View* views,U32 mask)
    {
        if (!available || frame!=LLFrameTimer::getFrameCount()) { ++meter.misses; return; }
        if (ranges.empty() || !mask) return;
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy lamp");
        const double start=LLTimer::getTotalSeconds();
        std::array<GLint,24> bounds{};
        std::optional<ScopedState> state;
        for (int i=0;i<6;i++)
        {
            if (!(mask&(1u<<i))) continue;
            const View& view=views[i];
            if (!(view.nearZ>0 && view.farZ>view.nearZ && view.tanX>0 && view.tanY>0)) continue;
            counts.clear(); offsets.clear();
            Rect rect;
            for (const auto& obj:ranges)
            {
                if (!rect.include(obj,view)) continue;
                counts.push_back(obj.count);
                offsets.push_back(obj.offset);
                meter.submitted+=obj.count/3;
                meter.own+=obj.own;
            }
            if (counts.empty()) continue;
            if (!state)
            {
                LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy state save");
                state.emplace();
            }
            ++meter.faces;
            const auto inner=rect.padded(3);
            std::copy(inner.begin(),inner.end(),bounds.begin()+4*i);
            LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy face submit");
            LL_PROFILE_GPU_ZONE("proxy depth and coverage");
            meter.pixels+=gpu.draw(view,i,rect,GLsizei(counts.size()),counts.data(),offsets.data());
        }
        if (!state) return;
        {
            LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("proxy state restore");
            state.reset();
        }
        bind();
        ++meter.lights;
        glProgramUniform4iv(program,glGetUniformLocation(program,"proxyBounds[0]"),6,bounds.data());
        glProgramUniform1f(program,glGetUniformLocation(program,"proxyFar"),views[0].farZ);
        meter.drawMs+=(LLTimer::getTotalSeconds()-start)*1000.;
    }
};

// Same lifetime and display-thread ownership as the projector atlases.
// No GL calls from static destructors or worker contexts.
inline thread_local Pass pass;
}
