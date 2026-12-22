// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <optional>
#include <type_traits>
#include "lllampbatch.h"
#include "lllampclip.h"
#include "llproxyapi.h"
#include "llproxygeometry.h"
#include "llproxyslang.inl"
#include "llwornslang.inl"

namespace llproxy
{
constexpr int pitch=544, halfInterior=256, unit=23;

struct Range
{
    Point center{},extent{};
    GLsizei count;
    const void* offset;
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

struct GLState
{
    GLint fbo,viewport[4],vao,program,active,ms,ubo,uniform;
    GLint msSampler;
    GLint64 start,size;
    GLboolean blend,colour[4];
    static constexpr GLenum switches[]={GL_DEPTH_TEST,GL_SCISSOR_TEST,GL_CULL_FACE,GL_STENCIL_TEST,
        GL_SAMPLE_ALPHA_TO_COVERAGE,GL_SAMPLE_COVERAGE,GL_SAMPLE_MASK,GL_DEPTH_CLAMP,GL_DITHER,GL_MULTISAMPLE,
        GL_CLIP_DISTANCE0};
    GLboolean prior[std::size(switches)];
    GLState()
    {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&fbo);
        glGetIntegerv(GL_VIEWPORT,viewport);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        glGetIntegerv(GL_UNIFORM_BUFFER_BINDING,&uniform);
        glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING,0,&ubo);
        glGetInteger64i_v(GL_UNIFORM_BUFFER_START,0,&start);
        glGetInteger64i_v(GL_UNIFORM_BUFFER_SIZE,0,&size);
        glGetIntegeri_v(GL_SAMPLER_BINDING,12,&msSampler);
        glActiveTexture(GL_TEXTURE12);
        glGetIntegerv(GL_TEXTURE_BINDING_2D_MULTISAMPLE_ARRAY,&ms);
        glGetBooleani_v(GL_COLOR_WRITEMASK,0,colour);
        blend=glIsEnabledi(GL_BLEND,0);
        for (size_t i=0;i<std::size(switches);++i)
        {
            prior[i]=glIsEnabled(switches[i]);
            if (switches[i]==GL_MULTISAMPLE) glEnable(switches[i]);
            else glDisable(switches[i]);
        }
        glColorMaski(0,GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    }
    ~GLState()
    {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);
        glBindVertexArray(vao);
        glUseProgram(program);
        if (ubo && size>0) glBindBufferRange(GL_UNIFORM_BUFFER,0,ubo,GLintptr(start),GLsizeiptr(size));
        else glBindBufferBase(GL_UNIFORM_BUFFER,0,ubo);
        glBindBuffer(GL_UNIFORM_BUFFER,uniform);
        glBindSampler(12,msSampler);
        glActiveTexture(GL_TEXTURE12);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,ms);
        glActiveTexture(active);
        for (size_t i=0;i<std::size(switches);++i)
        {
            if (prior[i]) glEnable(switches[i]);
            else glDisable(switches[i]);
        }
        if (blend) glEnablei(GL_BLEND,0);
        else glDisablei(GL_BLEND,0);
        glColorMaski(0,colour[0],colour[1],colour[2],colour[3]);
    }
};

// Save a unit only on first use, then reuse the same bindings across the
// whole packet. Restore just GL_TEXTURE_2D, including when its old name was
// zero. glBindTextureUnit(unit,0) would also unbind unrelated targets.
struct WornBindings
{
    const WornStream* stream;
    GLint before[WornStream::slots]{},samplers[WornStream::slots]{};
    unsigned touched=0;
    const WornStream::Batch* current=nullptr;
    explicit WornBindings(const WornStream* value) : stream(value) {}
    void bind(const WornStream::Batch& next)
    {
        if (current==&next) return;
        for (unsigned j=0;j<next.used;++j)
        {
            if (j>=touched)
            {
                glActiveTexture(GL_TEXTURE1+j);
                glGetIntegerv(GL_TEXTURE_BINDING_2D,&before[j]);
                glGetIntegeri_v(GL_SAMPLER_BINDING,j+1,&samplers[j]);
                glBindSampler(j+1,0);
                ++touched;
            }
            glBindTextureUnit(j+1,next.textures[j]);
        }
        current=&next;
    }
    ~WornBindings()
    {
        for (unsigned j=0;j<touched;++j)
        {
            glActiveTexture(GL_TEXTURE1+j);
            glBindTexture(GL_TEXTURE_2D,before[j]);
            glBindSampler(j+1,samplers[j]);
        }
        // The enclosing GLState restores the active unit last.
    }

    // Only the fitted wearer has source UV topology. Its range is always
    // first, with byte offset zero. Additional groups split this one range
    // at face boundaries. No light face or opaque index is drawn twice.
    void draw(GLsizei n,const GLsizei* counts,const void* const* offsets)
    {
        const auto& groups=stream->batches;
        if (groups.size()==1)
        {
            bind(groups.front());
            glMultiDrawElements(GL_TRIANGLES,counts,GL_UNSIGNED_INT,offsets,n);
            return;
        }
        for (size_t j=0;j<groups.size();++j)
        {
            const auto first=groups[j].first;
            const auto end=j+1<groups.size() ? groups[j+1].first : size_t(counts[0]);
            bind(groups[j]);
            glDrawElements(GL_TRIANGLES,GLsizei(end-first),GL_UNSIGNED_INT,
                           reinterpret_cast<const void*>(first*sizeof(Index)));
        }
        if (n>1) glMultiDrawElements(GL_TRIANGLES,counts+1,GL_UNSIGNED_INT,offsets+1,n-1);
    }
};

struct ScopedState
{
    GLState shared;
    WornBindings bindings;
    GLint func,box[4];
    GLboolean write,polygon;
    GLdouble depth[2];
    explicit ScopedState(const WornStream* worn=nullptr) : bindings(worn)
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
    GLuint caster=0,masked=0,resolve=0,depth=0,output=0,ms=0,faces[6]{},vao[3]{},buffers[4]{};
    static GLuint link(const char* vertex,const char* fragment)
    {
        // All caster vertices share this adapter. Never clip the resolve.
        std::vector<std::string> parts;
        if (vertex!=source::screen)
        {
            parts.emplace_back(vertex);
            if (!lllampclip::wrap(parts,true)) return 0;
        }
        GLuint id=glCreateProgram();
        for (GLenum stage:{GL_VERTEX_SHADER,GL_FRAGMENT_SHADER})
        {
            GLuint object=glCreateShader(stage);
            if (stage==GL_VERTEX_SHADER && !parts.empty())
            {
                std::vector<const char*> sources;
                for (const auto& part:parts) sources.push_back(part.c_str());
                glShaderSource(object,GLsizei(sources.size()),sources.data(),nullptr);
            }
            else glShaderSource(object,1,stage==GL_VERTEX_SHADER ? &vertex : &fragment,nullptr);
            glCompileShader(object);
            GLint compiled=0;
            glGetShaderiv(object,GL_COMPILE_STATUS,&compiled);
            if (!compiled)
            {
                char reason[1024]{};
                glGetShaderInfoLog(object,sizeof(reason),nullptr,reason);
                LL_WARNS("ProjectorShadows") << "Lamp caster stage " << reason << LL_ENDL;
                glDeleteShader(object);
                glDeleteProgram(id);
                return 0;
            }
            glAttachShader(id,object);
            glDeleteShader(object);
        }
        glLinkProgram(id);
        GLint linked=0;
        glGetProgramiv(id,GL_LINK_STATUS,&linked);
        if (linked) return id;
        char reason[1024]{};
        glGetProgramInfoLog(id,sizeof(reason),nullptr,reason);
        LL_WARNS("ProjectorShadows") << "Lamp caster link " << reason << LL_ENDL;
        glDeleteProgram(id);
        return 0;
    }

    bool init()
    {
        GLint samples=0,units=0;
        glGetIntegerv(GL_MAX_DEPTH_TEXTURE_SAMPLES,&samples);
        glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS,&units);
        if (samples<8 || units<=unit) return false;
        GLint count=0;
        glGetInternalformativ(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,GL_DEPTH_COMPONENT32F,GL_NUM_SAMPLE_COUNTS,1,&count);
        if (count<1 || count>128) return false;
        std::vector<GLint> supported(count);
        glGetInternalformativ(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,GL_DEPTH_COMPONENT32F,GL_SAMPLES,count,supported.data());
        if (std::find(supported.begin(),supported.end(),8)==supported.end()) return false;
        caster=link(source::cast,source::depth);
        resolve=link(source::screen,source::resolve);
        if (!caster || !resolve) return false;
        // This optional path must never disable the solid lamp pass.
        masked=link(source::wornCast,source::wornDepth);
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
        glCreateBuffers(4,buffers);
        glCreateVertexArrays(3,vao);
        for (const auto array:{vao[0],vao[2]})
        {
            glVertexArrayVertexBuffer(array,0,buffers[0],0,sizeof(Point));
            glVertexArrayElementBuffer(array,buffers[1]);
            glEnableVertexArrayAttrib(array,0);
            glVertexArrayAttribFormat(array,0,3,GL_FLOAT,GL_FALSE,0);
            glVertexArrayAttribBinding(array,0,0);
        }
        glVertexArrayVertexBuffer(vao[2],1,buffers[3],0,sizeof(WornStream::Vertex));
        glEnableVertexArrayAttrib(vao[2],1);
        glVertexArrayAttribFormat(vao[2],1,4,GL_FLOAT,GL_FALSE,0);
        glVertexArrayAttribBinding(vao[2],1,1);
        return true;
    }
    // A same-size replacement with inline data left the previous vertices
    // bound on Mesa D3D12. Orphan first, then fill once per pose before
    // the first light reads it. No waits or per-lamp geometry uploads.
    static void publish(GLuint buffer,GLsizeiptr bytes,const void* source)
    {
        glNamedBufferData(buffer,bytes,nullptr,GL_STREAM_DRAW);
        if (bytes) glNamedBufferSubData(buffer,0,bytes,source);
    }

    void upload(const Positions& positions,const Indices& indices,WornStream* worn=nullptr) const
    {
        publish(buffers[0],positions.size()*sizeof(Point),positions.data());
        publish(buffers[1],indices.size()*sizeof(Index),indices.data());
        if (masked && worn && !worn->batches.empty())
        {
            worn->vertices.resize(positions.size());
            publish(buffers[3],positions.size()*sizeof(WornStream::Vertex),worn->vertices.data());
        }
    }

    U32 draw(const View& v,int layer,const Rect& rect,GLsizei n,const GLsizei* counts,
             const void* const* offsets,WornBindings* worn=nullptr) const
    {
        const auto area=rect.padded(6);
        const int w=area[2]-area[0],h=area[3]-area[1];
        glScissor(area[0],area[1],w,h);
        constexpr float zoom=float(halfInterior*2)/pitch;
        const auto plane=lllampclip::projected(v.lens,zoom/v.tanX,zoom/v.tanY);
        const float settings[5][4]={
            {v.origin[0],v.origin[1],v.origin[2],v.nearZ},
            {v.right[0],v.right[1],v.right[2],zoom/v.tanX},
            {v.up[0],v.up[1],v.up[2],zoom/v.tanY},
            {v.front[0],v.front[1],v.front[2],v.farZ},
            {plane[0],plane[1],plane[2],0.f}
        };
        glNamedBufferData(buffers[2],sizeof(settings),settings,GL_STREAM_DRAW);
        glBindBufferBase(GL_UNIFORM_BUFFER,0,buffers[2]);
        if (plane[2]<0.f) glEnable(GL_CLIP_DISTANCE0);
        glEnable(GL_DEPTH_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,ms);
        const float one=1.f;
        glClearBufferfv(GL_DEPTH,0,&one);
        if (masked && n && !offsets[0] && worn && worn->stream && !worn->stream->batches.empty())
        {
            glUseProgram(masked);
            glBindVertexArray(vao[2]);
            worn->draw(n,counts,offsets);
        }
        else
        {
            glUseProgram(caster);
            glBindVertexArray(vao[0]);
            glMultiDrawElements(GL_TRIANGLES,counts,GL_UNSIGNED_INT,offsets,n);
        }
        glDisable(GL_DEPTH_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,faces[layer]);
        if (plane[2]<0.f) glDisable(GL_CLIP_DISTANCE0);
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
        GLint pack=0;
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pack);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
        glGetTextureSubImage(output,0,272,272,5,1,1,1,GL_RED_INTEGER,GL_UNSIGNED_INT,sizeof(value),&value);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,pack);
        return (value>>24)==8 && std::abs(int(value&4095)-819)<=1 && glGetError()==GL_NO_ERROR;
    }
    void release()
    {
        if (caster) glDeleteProgram(caster);
        if (masked) glDeleteProgram(masked);
        if (resolve) glDeleteProgram(resolve);
        glDeleteTextures(1,&depth);
        glDeleteTextures(1,&output);
        glDeleteFramebuffers(1,&ms);
        glDeleteFramebuffers(6,faces);
        glDeleteBuffers(4,buffers);
        glDeleteVertexArrays(3,vao);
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
    }
    template<typename Casters>
    void prepare(U32 now,const Casters& casters)
    {
        if (!gpu.caster || (available && frame==now)) return;
        model.begin();
        ranges.clear();
        // Own body and worn pieces have first access to cold cache work.
        for (bool own:{true,false})
        for (const auto& c:casters)
        {
            if (own!=c.own) continue;
            const size_t first=model.positions.size(),base=model.indices.size();
            if (!model.append(*c.avatar)) continue;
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
        }
        if (!ranges.empty())
        {
            gpu.upload(model.positions,model.indices,&model.worn);
        }
        frame=now;
        available=true;
    }

    // Consume this scratch result immediately in the following light draw.
    // Disable the previous publication even when this light has no atlas tile.
    void reset(GLuint program)
    {
        if (gpu.output) bind();
        glProgramUniform1f(program,glGetUniformLocation(program,"proxyFar"),0.f);
    }

    void collect(const View& view, Rect& rect)
    {
        if (!(view.nearZ>0 && view.farZ>view.nearZ && view.tanX>0 && view.tanY>0)) return;
        for (const auto& obj:ranges)
        {
            if (!rect.include(obj,view)) continue;
            counts.push_back(obj.count);
            offsets.push_back(obj.offset);
        }
    }

    // Plan the entire lamp before touching the array. Only nonempty faces
    // need layers. A split must not overwrite an earlier lamp's publication
    // before the lighting draw consumes it.
    bool stage(lllamp::Data& data, const lllamp::Casters& lamp, unsigned& used,
               std::optional<ScopedState>& state)
    {
        static_assert(lllamp::layers == std::extent_v<decltype(Device::faces)>);
        if (!lamp.mask) return true;
        Rect rect[lllamp::layers];
        size_t first[lllamp::layers+1]{};
        counts.clear();
        offsets.clear();
        unsigned demand = 0;
        for (unsigned i=0; i<lllamp::layers; ++i)
        {
            if (lamp.mask & (1u<<i)) collect(lamp.views[i],rect[i]);
            first[i+1] = counts.size();
            demand += first[i+1] != first[i];
        }
        if (used + demand > lllamp::layers) return false;
        if (!demand) return true;
        if (!state) state.emplace(&model.worn);
        unsigned route = 0;
        for (unsigned i=0; i<lllamp::layers; ++i)
        {
            const auto n = first[i+1]-first[i];
            if (!n) continue;
            const auto bounds = rect[i].padded(3);
            for (unsigned j=0; j<4; ++j) data.bounds[4*i+j] = float(bounds[j]);
            route |= used << (3*i);
            gpu.draw(lamp.views[i],int(used++),rect[i],GLsizei(n),
                     counts.data()+first[i],offsets.data()+first[i],&state->bindings);
        }
        data.route = float(route);
        data.farZ = lamp.views[0].farZ;
        return true;
    }

    // At most eight lamps and exactly the original six physical layers.
    // A six-face point always fits an empty array, so retry after drawing
    // the admitted prefix makes progress even for a fully occupied room.
    void submit(GLuint program, GLint location, lllamp::Packet& packet, bool screen)
    {
        if (gpu.output) bind();
        const bool posed = available && frame==LLFrameTimer::getFrameCount() && !ranges.empty();
        for (unsigned first=0; first<packet.count;)
        {
            unsigned end = first;
            unsigned used = 0;
            {
                std::optional<ScopedState> state;
                while (end<packet.count)
                {
                    if (posed && !stage(packet.data[end], packet.casters[end], used, state)) break;
                    ++end;
                }
            }
            const GLsizei count = GLsizei(end-first);
            glProgramUniform4fv(program,location,GLsizei(lllamp::stride)*count,packet.data[first].center.data());
            glDrawArraysInstanced(screen ? GL_TRIANGLES : GL_TRIANGLE_FAN,0,screen ? 3 : 8,count);
            first = end;
        }
    }

    void publish(GLuint program,const View* views,U32 mask)
    {
        if (!available || frame!=LLFrameTimer::getFrameCount()) return;
        if (ranges.empty() || !mask) return;
        std::array<GLint,24> bounds{};
        std::optional<ScopedState> state;
        for (int i=0;i<6;i++)
        {
            if (!(mask&(1u<<i))) continue;
            const View& view=views[i];
            counts.clear(); offsets.clear();
            Rect rect;
            collect(view,rect);
            if (counts.empty()) continue;
            if (!state)
            {
                state.emplace(&model.worn);
            }
            const auto inner=rect.padded(3);
            std::copy(inner.begin(),inner.end(),bounds.begin()+4*i);
            gpu.draw(view,i,rect,GLsizei(counts.size()),counts.data(),offsets.data(),&state->bindings);
        }
        if (!state) return;
        state.reset();
        bind();
        glProgramUniform4iv(program,glGetUniformLocation(program,"proxyBounds[0]"),6,bounds.data());
        glProgramUniform1f(program,glGetUniformLocation(program,"proxyFar"),views[0].farZ);
    }
};

// Same lifetime and display-thread ownership as the projector atlases.
// No GL calls from static destructors or worker contexts.
inline thread_local Pass pass;
}
