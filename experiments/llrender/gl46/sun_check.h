// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include <bit>
#include "../core/sun_batch.h"
#include "../proof/generated/sun_depth.inl"

namespace render::gl46
{
// One directional batch at a time. Live and private paths share the
// candidate store, commands and placements. Only private comparisons
// allocate reference geometry, targets and queries.
class SunCheck final
{
public:
    using Serial=std::uint64_t;
    struct Result
    {
        Serial display{}, cascade{}, faces{}, samples{}, changed{}, hits{}, uploads{}, indices{};
    };
private:
    using Batch=sun::Batch;
    static constexpr unsigned capacity=2u<<20;
    Device& d;
    Api& gl;
    mesh::Store store;
    struct Resident
    {
        mesh::Slice slice;
        std::vector<float> positions;
        std::vector<std::uint16_t> indices;
        Serial used;
    };
    std::map<mesh::Key,Resident> resident;
    Receipt pending{}, live{};
    bool failedAfterDraw{};
    Result result;
    Handle positions{}, indices{}, baked{}, elements{}, commands{}, table{};
    Handle original{}, project{}, compare{}, solid{}, refDepth{}, newDepth{};
    GLuint oldVAO{}, newVAO{}, emptyFBO{}, queries[2]{};
    unsigned width{},height{};
    PFNGLGETQUERYIVPROC query;
    PFNGLBEGINQUERYPROC start;
    PFNGLENDQUERYPROC end;
    PFNGLENABLEIPROC enable;
    PFNGLDISABLEIPROC disable;
    PFNGLVIEWPORTINDEXEDFVPROC viewport;
    PFNGLGETFLOATI_VPROC getFloat;
    PFNGLGETINTEGER64I_VPROC getLong;
    PFNGLCOPYNAMEDBUFFERSUBDATAPROC copy;
    PFNGLNAMEDFRAMEBUFFERPARAMETERIPROC parameter;
    PFNGLDRAWELEMENTSBASEVERTEXPROC draw;
    PFNGLGETDOUBLEI_VPROC getDouble;
    PFNGLDEPTHRANGEINDEXEDPROC depthRange;

    Handle buffer(Serial size)
    {
        d.admit(size);
        Device::Allocation a{Device::Type::mesh,0,0,{},size};
        gl.CreateBuffers(1,&a.name);
        gl.NamedBufferStorage(a.name,GLsizeiptr(size),nullptr,0);
        Handle h;
        try { Device::check("sun storage"); h=d.keep(a); }
        catch (...) { d.destroy(a); throw; }
        d.planner.buffer(h.id,size);
        return h;
    }
    GLuint name(Handle h) { return d.get(h,Device::Type::mesh).name; }
    void array(GLuint& vao,Handle vertex,Handle index)
    {
        gl.CreateVertexArrays(1,&vao);
        gl.EnableVertexArrayAttrib(vao,0);
        gl.VertexArrayAttribFormat(vao,0,4,GL_FLOAT,GL_FALSE,0);
        gl.VertexArrayAttribBinding(vao,0,0);
        gl.VertexArrayVertexBuffer(vao,0,name(vertex),0,16);
        gl.VertexArrayElementBuffer(vao,name(index));
    }
    void geometry()
    {
        if (newVAO) return;
        positions=buffer(capacity);
        indices=buffer(capacity);
        commands=buffer(Batch::maxFaces*sizeof(arena::Indexed));
        table=buffer((Batch::maxFaces+1)*sizeof(sun::State));
        array(newVAO,positions,indices);
        Device::check("sun candidate geometry");
    }
    void allocate(unsigned w,unsigned h)
    {
        geometry();
        if (!oldVAO)
        {
            baked=buffer(Batch::maxVertices*16);
            elements=buffer(Batch::maxIndices*2);
            array(oldVAO,baked,elements);
            gl.GenQueries(2,queries);
            gl.CreateFramebuffers(1,&emptyFBO);
            gl.NamedFramebufferDrawBuffer(emptyFBO,GL_NONE);
            gl.NamedFramebufferReadBuffer(emptyFBO,GL_NONE);
        }
        if (w==width && h==height) return;
        for (auto* target:{&refDepth,&newDepth})
        {
            if (target->id) { d.retire(*target); *target={}; }
            *target=d.image({w,h,Format::depth24,true});
        }
        // No texture is ever sampled while attached for drawing.
        parameter(emptyFBO,GL_FRAMEBUFFER_DEFAULT_WIDTH,GLint(w));
        parameter(emptyFBO,GL_FRAMEBUFFER_DEFAULT_HEIGHT,GLint(h));
        if (gl.CheckNamedFramebufferStatus(emptyFBO,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("sun comparison target incomplete");
        Device::check("private sun targets");
        width=w;
        height=h;
    }

    struct Copy { Handle handle; std::size_t src, dst, size; };
    template<class Source>
    static bool matches(const Source& source,const sun::Face& face)
    {
        return source.indices==face.indices && source.positions.size()==face.positions.size() &&
               !std::memcmp(source.positions.data(),face.positions.data(),face.positions.size()*sizeof(float));
    }

    void stage(const Batch& batch,Serial serial,bool comparison)
    {
        using sync::Range;
        using sync::Stage;
        using A=sync::Access;
        auto& ring=*d.ring;
        store.collect(d.completed());
        std::vector<Copy> copies;
        std::vector<sync::Use> writes,reads;
        std::vector<float> mirror;
        std::vector<std::uint16_t> rebased;
        std::vector<arena::Indexed> indirect;
        std::vector<sun::State> states(1);
        auto send=[&](Handle h,std::size_t offset,const auto& items) {
            const auto bytes=std::as_bytes(std::span(items));
            copies.push_back({h,ring.push(bytes.data(),bytes.size()),offset,bytes.size()});
            writes.push_back({Range::buffer(h.id,offset,bytes.size()),serial,Stage::transfer,A::transferWrite});
        };
        for (const auto& face:batch.faces)
        {
            auto it=resident.find(face.key);
            if (it==resident.end() || !matches(it->second,face))
            {
                if (it!=resident.end() && it->second.used==serial)
                    throw std::invalid_argument("conflicting sun mesh identity");
                const auto slice=store.putPositions(face.key,serial,face.positions,face.indices,
                    [&](const mesh::Slice& s) {
                        send(positions,16u*s.vertex,face.positions);
                        send(indices,2u*s.index,face.indices);
                    });
                if (!slice) throw std::length_error("sun mesh store full");
                it=resident.insert_or_assign(face.key,Resident{*slice,face.positions,face.indices,0}).first;
                ++result.uploads;
            }
            else ++result.hits;
            auto& current=it->second;
            auto& s=current.slice;
            if (current.used!=serial)
            {
                reads.push_back({Range::buffer(positions.id,16u*s.vertex,16u*s.vertices),s.revision,Stage::vertexInput,A::vertex});
                reads.push_back({Range::buffer(indices.id,2u*s.index,2u*s.indices),s.revision,Stage::vertexInput,A::index});
                store.touch(s.handle,serial);
                current.used=serial;
            }
            indirect.push_back(s.command(mesh::Index(states.size())));
            states.push_back(face.state);
            if (comparison)
            {
                mirror.insert(mirror.end(),face.baked.begin(),face.baked.end());
                rebased.insert(rebased.end(),face.reference.begin(),face.reference.end());
            }
        }
        // Bounded working set. Retire only after the previous submission
        // completed. Retain all shared sources across adjacent samples.
        for (auto it=resident.begin();it!=resident.end();)
        {
            if (it->second.used!=serial)
            {
                store.remove(it->second.slice.handle);
                it=resident.erase(it);
            }
            else ++it;
        }
        auto stream=[&](Handle h,const auto& items,Stage stage,A access) {
            send(h,0,items);
            reads.push_back({Range::buffer(h.id,0,copies.back().size),serial,stage,access});
        };
        if (comparison)
        {
            stream(baked,mirror,Stage::vertexInput,A::vertex);
            stream(elements,rebased,Stage::vertexInput,A::index);
            for (auto h:{refDepth,newDepth})
                reads.push_back({Range::image(h.id),serial,Stage::depthTests,A::depthWrite});
        }
        stream(commands,indirect,Stage::indirect,A::indirect);
        stream(table,states,Stage::vertex,A::storageRead);
        const auto upload=d.planner.step(serial,writes);
        const auto raster=d.planner.step(serial,reads);
        ring.publish(GL_BUFFER_UPDATE_BARRIER_BIT);
        d.lower(upload);
        for (const auto& item:copies)
        {
            copy(ring.buffer(),name(item.handle),item.src,item.dst,item.size);
            ++d.stats.uploads;
            d.stats.bytes+=item.size;
        }
        d.lower(raster);
    }

    void render(const Batch& batch,Serial serial)
    {
        const auto& a=d.get(refDepth,Device::Type::texture);
        const auto& b=d.get(newDepth,Device::Type::texture);
        const auto ref=d.get(original,Device::Type::program).name;
        const auto next=d.get(project,Device::Type::program).name;
        const auto test=d.get(compare,Device::Type::program).name;
        const auto rows=name(table),args=name(commands);
        const auto read=d.planner.step(serial,{
            {sync::Range::image(refDepth.id),serial,sync::Stage::fragment,sync::Access::sample},
            {sync::Range::image(newDepth.id),serial,sync::Stage::fragment,sync::Access::sample}});
        // Resolve handles and planner allocations before borrowing GL state.
        GLint oldProgram{},oldArray{},fbo{},indirect{},generic{},indexed{},func{},front{},side{},polygon[2]{};
        GLint active{},textures[2]{},samplers[2]{},origin{},mode{};
        GLint64 offset{},size{};
        GLfloat area[4]{};
        GLdouble range[2]{};
        GLboolean mask{};
        glGetIntegerv(GL_CURRENT_PROGRAM,&oldProgram);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&oldArray);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&fbo);
        glGetIntegerv(GL_DRAW_INDIRECT_BUFFER_BINDING,&indirect);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
        gl.GetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,0,&indexed);
        if (indexed)
        {
            getLong(GL_SHADER_STORAGE_BUFFER_START,0,&offset);
            getLong(GL_SHADER_STORAGE_BUFFER_SIZE,0,&size);
        }
        glGetIntegerv(GL_DEPTH_FUNC,&func);
        glGetBooleanv(GL_DEPTH_WRITEMASK,&mask);
        glGetIntegerv(GL_FRONT_FACE,&front);
        glGetIntegerv(GL_CULL_FACE_MODE,&side);
        glGetIntegerv(GL_POLYGON_MODE,polygon);
        glGetIntegerv(GL_CLIP_ORIGIN,&origin);
        glGetIntegerv(GL_CLIP_DEPTH_MODE,&mode);
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        getDouble(GL_DEPTH_RANGE,0,range);
        getFloat(GL_VIEWPORT,0,area);
        for (GLuint i=0;i<2;++i)
        {
            gl.ActiveTexture(GL_TEXTURE1+i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D,&textures[i]);
            gl.GetIntegeri_v(GL_SAMPLER_BINDING,i+1,&samplers[i]);
        }
        const bool scissor=glIsEnabled(GL_SCISSOR_TEST)!=0;
        if (scissor) disable(GL_SCISSOR_TEST,0);
        constexpr GLenum flags[]={GL_DEPTH_TEST,GL_CULL_FACE,GL_DEPTH_CLAMP,GL_STENCIL_TEST,
            GL_RASTERIZER_DISCARD,GL_PRIMITIVE_RESTART,GL_PRIMITIVE_RESTART_FIXED_INDEX,
            GL_POLYGON_OFFSET_FILL,GL_SAMPLE_MASK,GL_SAMPLE_COVERAGE,GL_SAMPLE_ALPHA_TO_COVERAGE,
            GL_CLIP_DISTANCE0,GL_CLIP_DISTANCE1,GL_CLIP_DISTANCE2,GL_CLIP_DISTANCE3,
            GL_CLIP_DISTANCE4,GL_CLIP_DISTANCE5,GL_CLIP_DISTANCE6,GL_CLIP_DISTANCE7};
        GLboolean was[std::size(flags)]{};
        for (std::size_t i=0;i<std::size(flags);++i)
        {
            was[i]=glIsEnabled(flags[i]);
            if (i<3) glEnable(flags[i]); else glDisable(flags[i]);
        }
        gl.ClipControl(GL_LOWER_LEFT,GL_NEGATIVE_ONE_TO_ONE);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LESS);
        depthRange(0,0.,1.);
        glFrontFace(GL_CCW);
        glCullFace(GL_BACK);
        glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
        const GLfloat extent[]={0,0,float(width),float(height)},clear=1;
        viewport(0,extent);
        gl.ClearNamedFramebufferfv(a.fbo,GL_DEPTH,0,&clear);
        gl.ClearNamedFramebufferfv(b.fbo,GL_DEPTH,0,&clear);

        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,a.fbo);
        gl.UseProgram(ref);
        gl.BindVertexArray(oldVAO);
        start(GL_SAMPLES_PASSED,queries[0]);
        GLint base=0;
        std::uintptr_t first=0;
        for (const auto& face:batch.faces)
        {
            gl.ProgramUniformMatrix4fv(ref,0,1,GL_FALSE,face.state.clip.data());
            draw(GL_TRIANGLES,GLsizei(face.reference.size()),GL_UNSIGNED_SHORT,
                 reinterpret_cast<const void*>(first),base);
            base+=GLint(face.baked.size()/4);
            first+=face.reference.size()*2;
        }
        end(GL_SAMPLES_PASSED);

        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,b.fbo);
        gl.UseProgram(next);
        gl.BindVertexArray(newVAO);
        gl.BindBufferRange(GL_SHADER_STORAGE_BUFFER,0,rows,0,(batch.faces.size()+1)*sizeof(sun::State));
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,args);
        gl.MultiDrawElementsIndirect(GL_TRIANGLES,GL_UNSIGNED_SHORT,nullptr,GLsizei(batch.faces.size()),0);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,emptyFBO);
        d.lower(read);
        glDisable(GL_CULL_FACE);
        glDisable(GL_DEPTH_TEST);
        gl.UseProgram(test);
        gl.BindVertexArray(d.vao);
        gl.BindTextureUnit(1,a.name);
        gl.BindTextureUnit(2,b.name);
        gl.BindSampler(1,0);
        gl.BindSampler(2,0);
        start(GL_SAMPLES_PASSED,queries[1]);
        glDrawArrays(GL_TRIANGLES,0,3);
        end(GL_SAMPLES_PASSED);

        for (GLuint i=0;i<2;++i)
        {
            gl.ActiveTexture(GL_TEXTURE1+i);
            glBindTexture(GL_TEXTURE_2D,textures[i]);
            gl.BindSampler(i+1,samplers[i]);
        }
        gl.ActiveTexture(active);
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,indirect);
        if (indexed && size>0) gl.BindBufferRange(GL_SHADER_STORAGE_BUFFER,0,indexed,offset,size);
        else gl.BindBufferBase(GL_SHADER_STORAGE_BUFFER,0,indexed);
        gl.BindBuffer(GL_SHADER_STORAGE_BUFFER,generic);
        gl.UseProgram(oldProgram);
        gl.BindVertexArray(oldArray);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
        gl.ClipControl(origin,mode);
        depthRange(0,range[0],range[1]);
        glDepthMask(mask);
        glDepthFunc(func);
        glFrontFace(front);
        glCullFace(side);
        glPolygonMode(GL_FRONT_AND_BACK,polygon[0]);
        viewport(0,area);
        if (scissor) enable(GL_SCISSOR_TEST,0);
        for (std::size_t i=0;i<std::size(flags);++i)
            if (was[i]) glEnable(flags[i]); else glDisable(flags[i]);
        Device::check("sun D24 comparison");
    }

public:
    template<class Loader>
    SunCheck(Device& device,Loader lookup,const char* candidate=sun_shader::project)
        :d(device),gl(device.gl),store(device.identity(),1,false,capacity)
    {
#define SUN_PROC(name,type,entry) name=reinterpret_cast<type>(lookup(entry)); if (!name) throw std::runtime_error(entry)
        SUN_PROC(query,PFNGLGETQUERYIVPROC,"glGetQueryiv");
        SUN_PROC(start,PFNGLBEGINQUERYPROC,"glBeginQuery");
        SUN_PROC(end,PFNGLENDQUERYPROC,"glEndQuery");
        SUN_PROC(enable,PFNGLENABLEIPROC,"glEnablei");
        SUN_PROC(disable,PFNGLDISABLEIPROC,"glDisablei");
        SUN_PROC(viewport,PFNGLVIEWPORTINDEXEDFVPROC,"glViewportIndexedfv");
        SUN_PROC(getFloat,PFNGLGETFLOATI_VPROC,"glGetFloati_v");
        SUN_PROC(getLong,PFNGLGETINTEGER64I_VPROC,"glGetInteger64i_v");
        SUN_PROC(copy,PFNGLCOPYNAMEDBUFFERSUBDATAPROC,"glCopyNamedBufferSubData");
        SUN_PROC(parameter,PFNGLNAMEDFRAMEBUFFERPARAMETERIPROC,"glNamedFramebufferParameteri");
        SUN_PROC(draw,PFNGLDRAWELEMENTSBASEVERTEXPROC,"glDrawElementsBaseVertex");
        SUN_PROC(getDouble,PFNGLGETDOUBLEI_VPROC,"glGetDoublei_v");
        SUN_PROC(depthRange,PFNGLDEPTHRANGEINDEXEDPROC,"glDepthRangeIndexed");
#undef SUN_PROC
        // Unqualified Firestorm 7.2.5 shadow position expression on the
        // existing baked stream. Independent of candidate vertex arithmetic.
        original=d.program(R"(#version 460
layout(location=0) in vec3 position;
layout(location=0) uniform mat4 mvp;
void main(){ gl_Position=mvp*vec4(position.xyz,1.0); }
)",sun_shader::depthOnly,[](GLuint){});
        project=d.program(candidate,sun_shader::depthOnly,[](GLuint){});
        solid=d.program(candidate,sun_shader::white,[](GLuint){});
        compare=d.program(sun_shader::screen,sun_shader::difference,[](GLuint){});
    }
    SunCheck(const SunCheck&)=delete;
    SunCheck& operator=(const SunCheck&)=delete;

private:
    static bool valid(const Batch& batch,bool comparison)
    {
        if (!batch.display || batch.cascade>=4 || !batch.width || !batch.height ||
            batch.width>4096 || batch.height>4096 || batch.faces.empty() ||
            batch.faces.size()>Batch::maxFaces) return false;
        std::size_t vertices=0,count=0;
        const auto finite=[](const auto& values) {
            for (float v:values)
                if ((std::bit_cast<std::uint32_t>(v)&0x7f800000u)==0x7f800000u) return false;
            return true;
        };
        for (auto it=batch.faces.begin();it!=batch.faces.end();++it)
        {
            const auto& f=*it;
            const auto n=f.positions.size()/4;
            vertices+=n;
            count+=f.indices.size();
            if (!n || f.positions.size()%4 || f.indices.empty() || f.indices.size()%3 ||
                vertices>Batch::maxVertices || count>Batch::maxIndices ||
                !finite(f.positions) || !finite(f.state.relative) || !finite(f.state.clip) ||
                *std::max_element(f.indices.begin(),f.indices.end())>=n) return false;
            if (comparison && (f.baked.size()!=f.positions.size() || f.indices.size()!=f.reference.size() ||
                !finite(f.baked) || *std::max_element(f.reference.begin(),f.reference.end())>=n)) return false;
            // Detect conflicting sources before modifying the resident store.
            for (auto prev=batch.faces.begin();prev!=it;++prev)
                if (prev->key==f.key)
                {
                    if (!matches(*prev,f)) return false;
                    break;
                }
        }
        return true;
    }

public:
    // Admission hint for the caller before it constructs a batch. Only
    // collect() may consume a comparison. Live work has no query result.
    bool readyLive()
    {
        if (failedAfterDraw || pending.serial) return false;
        const auto blocked=d.ring->blockingSerial();
        if (live.serial || blocked>d.completed())
        {
            d.poll();
            if (live.serial>d.completed() || blocked>d.completed()) return false;
            live={};
        }
        return true;
    }

    // The host owns the cascade, raster state and depth convention. A false
    // result or exception always precedes MDI, so the caller may fall back.
    // Once issued, even a failed fence must never trigger a second draw.
    bool liveFailed() const noexcept { return failedAfterDraw; }
    bool drawLive(const Batch& batch)
    {
        if (!readyLive() || !valid(batch,false)) return false;
        const auto receipt=d.nextReceipt();
        const auto serial=receipt.serial;
        GLint target{};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&target);
        if (!target || gl.CheckNamedFramebufferStatus(target,GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            return false;
        geometry();
        if (!d.ring->begin(d.completed())) return false;
        bool issued=false;
        try
        {
            result={};
            stage(batch,serial,false);
            const auto shader=d.get(solid,Device::Type::program).name;
            const auto rows=name(table),args=name(commands);
            Device::check("live sun upload");

            GLint program{},vao{},indirect{},generic{},indexed{};
            GLint64 offset{},size{};
            glGetIntegerv(GL_CURRENT_PROGRAM,&program);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
            glGetIntegerv(GL_DRAW_INDIRECT_BUFFER_BINDING,&indirect);
            glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
            gl.GetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,0,&indexed);
            if (indexed)
            {
                getLong(GL_SHADER_STORAGE_BUFFER_START,0,&offset);
                getLong(GL_SHADER_STORAGE_BUFFER_SIZE,0,&size);
            }
            Device::check("live sun host bindings");
            // No allocations, handle lookups or exceptions while borrowed.
            gl.UseProgram(shader);
            gl.BindVertexArray(newVAO);
            gl.BindBufferRange(GL_SHADER_STORAGE_BUFFER,0,rows,0,(batch.faces.size()+1)*sizeof(sun::State));
            gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,args);
            if (glGetError()==GL_NO_ERROR)
            {
                gl.MultiDrawElementsIndirect(GL_TRIANGLES,GL_UNSIGNED_SHORT,nullptr,GLsizei(batch.faces.size()),0);
                issued=true;
            }
            gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,indirect);
            if (indexed && size>0) gl.BindBufferRange(GL_SHADER_STORAGE_BUFFER,0,indexed,offset,size);
            else gl.BindBufferBase(GL_SHADER_STORAGE_BUFFER,0,indexed);
            gl.BindBuffer(GL_SHADER_STORAGE_BUFFER,generic);
            gl.UseProgram(program);
            gl.BindVertexArray(vao);
            if (!issued) throw std::runtime_error("live sun bindings");
            Device::check("live sun draw");
            d.timeline.submit();
            d.ring->seal(serial);
            for (auto h:{positions,indices,commands,table})
                d.get(h,Device::Type::mesh).last=serial;
            d.get(solid,Device::Type::program).last=serial;
            live=receipt;
            return true;
        }
        catch (...)
        {
            d.faulted=true;
            if (!issued) throw;
            failedAfterDraw=true;
            return true;
        }
    }

    bool submit(const Batch& batch)
    {
        if (!readyLive() || batch.faces.empty()) return false;
        d.poll();
        GLint busy{};
        query(GL_SAMPLES_PASSED,GL_CURRENT_QUERY,&busy);
        if (busy) return false;
        if (!valid(batch,true)) throw std::invalid_argument("invalid sun batch");
        result={batch.display,batch.cascade,batch.faces.size()};
        for (const auto& f:batch.faces) result.indices+=f.indices.size();
        const auto receipt=d.nextReceipt();
        const auto serial=receipt.serial;
        allocate(batch.width,batch.height);
        if (!d.ring->begin(d.completed())) return false;
        try
        {
            stage(batch,serial,true);
            render(batch,serial);
            d.timeline.submit();
            d.ring->seal(serial);
            for (auto h:{positions,indices,baked,elements,commands,table})
                d.get(h,Device::Type::mesh).last=serial;
            for (auto h:{refDepth,newDepth}) d.get(h,Device::Type::texture).last=serial;
            for (auto h:{original,project,compare}) d.get(h,Device::Type::program).last=serial;
            pending=receipt;
            return true;
        }
        catch (...) { d.faulted=true; throw; }
    }

    std::optional<Result> collect()
    {
        if (!pending.serial) return {};
        d.poll();
        if (d.completed()<pending.serial) return {};
        GLuint64 counts[2]{};
        for (unsigned i=0;i<2;++i) gl.GetQueryObjectui64v(queries[i],GL_QUERY_RESULT,&counts[i]);
        Device::check("sun queries");
        pending={};
        result.samples=counts[0];
        result.changed=counts[1];
        return result;
    }
    std::optional<Result> close()
    {
        d.owner();
        if (pending.serial) d.wait(pending);
        if (live.serial) d.wait(live);
        auto last=collect();
        if (oldVAO) gl.DeleteVertexArrays(1,&oldVAO);
        if (newVAO) gl.DeleteVertexArrays(1,&newVAO);
        if (emptyFBO) gl.DeleteFramebuffers(1,&emptyFBO);
        if (queries[0]) gl.DeleteQueries(2,queries);
        for (auto h:{positions,indices,baked,elements,commands,table,refDepth,newDepth,original,project,compare,solid})
            if (h.id) d.retire(h);
        return last;
    }
};
}
