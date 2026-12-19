// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include "../adapters/live_world.h"
#include "../core/mesh_arena.h"
#include "../proof/generated/window_geometry.inl"

namespace render::gl46
{
// One private, flat position pass. No visible material, pose or shadow
// buffer is repurposed. One outstanding query also gates the small command
// and state buffers. Static arena offsets outlive that query and the ring.
class GeometryCheck final
{
public:
    struct Result
    {
        std::uint64_t display{}, indices{}, samples{}, ranges{}, sources{};
        std::uint64_t hits{}, shared{}, meshBytes{}, compacted{};
    };
private:
    using Mesh=live::Canary;
    using Serial=std::uint64_t;
    struct alignas(16) State
    {
        live::Matrix model,view,projection;
        live::Vec4 tint;
        std::array<live::Index,4> keys;
    };
    static_assert(sizeof(State)==224 && offsetof(State,tint)==192 && offsetof(State,keys)==208);
    static constexpr auto vertices=Mesh::vertexBudget*3, indices=Mesh::indexBudget*3;
    Device& d;
    Api& gl;
    PFNGLGETQUERYIVPROC getQuery;
    PFNGLBEGINQUERYPROC start;
    PFNGLENDQUERYPROC end;
    PFNGLENABLEIPROC enable;
    PFNGLDISABLEIPROC disable;
    PFNGLVIEWPORTINDEXEDFVPROC setViewport;
    PFNGLGETFLOATI_VPROC getFloat;
    PFNGLGETINTEGER64I_VPROC getInteger64;
    PFNGLCOPYNAMEDBUFFERSUBDATAPROC copy;
    PFNGLCOLORMASKIPROC colorMask;
    Handle program{}, target{}, positions{}, elements{}, commands{}, table{};
    GLuint vao{}, query{};
    Receipt pending{};
    Result result;
    arena::StaticArena cache{vertices,indices,Mesh::drawBudget*3};

    Handle allocate(Serial bytes)
    {
        d.admit(bytes);
        Device::Allocation a{Device::Type::mesh,0,0,{},bytes};
        gl.CreateBuffers(1,&a.name);
        gl.NamedBufferStorage(a.name,GLsizeiptr(bytes),nullptr,0);
        Handle h;
        try { Device::check("static arena storage"); h=d.keep(a); }
        catch (...) { d.destroy(a); throw; }
        d.planner.buffer(h.id,bytes);
        return h;
    }
    Device::Allocation& storage(Handle h) { return d.get(h,Device::Type::mesh); }

    void allocatePass()
    {
        target=d.image({256,144,Format::rgba8,true});
        positions=allocate(vertices*sizeof(live::Vec4));
        elements=allocate(indices*sizeof(live::Index));
        commands=allocate(Mesh::drawBudget*sizeof(arena::Indexed));
        table=allocate((Mesh::drawBudget+1)*sizeof(State));
        gl.CreateVertexArrays(1,&vao);
        gl.GenQueries(1,&query);
        gl.EnableVertexArrayAttrib(vao,0);
        gl.VertexArrayAttribFormat(vao,0,4,GL_FLOAT,GL_FALSE,0);
        gl.VertexArrayAttribBinding(vao,0,0);
        gl.VertexArrayVertexBuffer(vao,0,storage(positions).name,0,sizeof(live::Vec4));
        gl.VertexArrayElementBuffer(vao,storage(elements).name);
        Device::check("static arena layout");
    }

    struct UploadRange { Handle buffer; std::size_t src, dst, size; };

    void stage(const arena::Batch& batch,std::span<const State> rows,
               std::span<const arena::Mesh> meshes,Serial serial)
    {
        using sync::Range;
        using sync::Stage;
        using A=sync::Access;
        auto& ring=*d.ring;
        std::vector<UploadRange> copies;
        std::vector<sync::Use> writes,reads;
        const auto append=[&](Handle h, std::size_t offset, const auto& items) {
            if (items.empty()) return;
            const auto bytes=std::as_bytes(std::span(items));
            const auto begin=offset*sizeof(items[0]);
            copies.push_back({h,ring.push(bytes.data(),bytes.size()),begin,bytes.size()});
            writes.push_back({Range::buffer(h.id,begin,bytes.size()),serial,Stage::transfer,A::transferWrite});
        };
        append(positions,batch.vertexStart,batch.vertices);
        append(elements,batch.indexStart,batch.indices);
        append(commands,0,batch.commands);
        append(table,0,rows);
        for (std::size_t i=0;i<meshes.size();++i)
        {
            const auto& draw=batch.commands[i];
            const auto rev=batch.revisions[i];
            reads.push_back({Range::buffer(positions.id,std::size_t(draw.baseVertex)*sizeof(live::Vec4),
                                           meshes[i].vertices.size_bytes()),rev,Stage::vertexInput,A::vertex});
            reads.push_back({Range::buffer(elements.id,std::size_t(draw.firstIndex)*sizeof(live::Index),
                                           meshes[i].indices.size_bytes()),rev,Stage::vertexInput,A::index});
        }
        reads.push_back({Range::buffer(commands.id,0,batch.commands.size()*sizeof(arena::Indexed)),
                         serial,Stage::indirect,A::indirect});
        reads.push_back({Range::buffer(table.id,0,rows.size_bytes()),serial,Stage::vertex,A::storageRead});
        reads.push_back({Range::image(target.id),serial,Stage::colorOutput,A::colorWrite});

        // Resolve all range and version dependencies before publishing bytes.
        const auto transfer=d.planner.step(serial,writes);
        const auto raster=d.planner.step(serial,reads);
        ring.publish(GL_BUFFER_UPDATE_BARRIER_BIT);
        d.lower(transfer);
        for (const auto& upload:copies)
        {
            auto& dst=storage(upload.buffer);
            copy(ring.buffer(),dst.name,upload.src,upload.dst,upload.size);
            ++d.stats.uploads;
            d.stats.bytes+=upload.size;
        }
        d.lower(raster);
    }

    void drawBatch(GLuint fbo, GLuint shader, GLsizei count)
    {
        // Preserve indexed state independently. In particular a range bound
        // to SSBO zero can differ from the generic storage binding.
        GLint previous{},array{},drawFbo{},indirect{},generic{},indexed{};
        GLint64 offset{},size{};
        GLfloat viewport[4]{};
        GLboolean rgba[4]{};
        glGetIntegerv(GL_CURRENT_PROGRAM,&previous);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&array);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&drawFbo);
        glGetIntegerv(GL_DRAW_INDIRECT_BUFFER_BINDING,&indirect);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
        gl.GetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,0,&indexed);
        if (indexed)
        {
            getInteger64(GL_SHADER_STORAGE_BUFFER_START,0,&offset);
            getInteger64(GL_SHADER_STORAGE_BUFFER_SIZE,0,&size);
        }
        getFloat(GL_VIEWPORT,0,viewport);
        glGetBooleanv(GL_COLOR_WRITEMASK,rgba);
        const bool clip=glIsEnabled(GL_SCISSOR_TEST)!=0;
        const bool blend=glIsEnabled(GL_BLEND)!=0;
        if (clip) disable(GL_SCISSOR_TEST,0);
        if (blend) disable(GL_BLEND,0);
        colorMask(0,GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        constexpr GLenum flags[]={GL_CULL_FACE,GL_RASTERIZER_DISCARD,GL_DITHER,GL_COLOR_LOGIC_OP,
            GL_PRIMITIVE_RESTART,GL_PRIMITIVE_RESTART_FIXED_INDEX,GL_SAMPLE_MASK,GL_SAMPLE_COVERAGE};
        std::array<GLboolean,std::size(flags)> enabled{};
        for (std::size_t i=0;i<enabled.size();++i)
            if ((enabled[i]=glIsEnabled(flags[i]))!=0) glDisable(flags[i]);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
        constexpr GLfloat extent[]={0,0,256,144};
        constexpr GLfloat clear[]={0,0,0,0};
        gl.ClearNamedFramebufferfv(fbo,GL_COLOR,0,clear);
        setViewport(0,extent);
        gl.BindVertexArray(vao);
        gl.UseProgram(shader);
        gl.BindBufferRange(GL_SHADER_STORAGE_BUFFER,0,storage(table).name,0,(count+1)*sizeof(State));
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,storage(commands).name);
        start(GL_SAMPLES_PASSED,query);
        gl.MultiDrawElementsIndirect(GL_TRIANGLES,GL_UNSIGNED_INT,nullptr,count,0);
        end(GL_SAMPLES_PASSED);
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,indirect);
        if (indexed && size>0) gl.BindBufferRange(GL_SHADER_STORAGE_BUFFER,0,indexed,offset,size);
        else gl.BindBufferBase(GL_SHADER_STORAGE_BUFFER,0,indexed);
        gl.BindBuffer(GL_SHADER_STORAGE_BUFFER,generic);
        gl.UseProgram(previous);
        gl.BindVertexArray(array);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,drawFbo);
        setViewport(0,viewport);
        colorMask(0,rgba[0],rgba[1],rgba[2],rgba[3]);
        if (blend) enable(GL_BLEND,0);
        if (clip) enable(GL_SCISSOR_TEST,0);
        for (std::size_t i=0;i<enabled.size();++i) if (enabled[i]) glEnable(flags[i]);
        Device::check("static arena indirect draw");
    }

public:
    template<class Loader>
    GeometryCheck(Device& device, Loader lookup): d(device), gl(device.gl)
    {
        getQuery=reinterpret_cast<PFNGLGETQUERYIVPROC>(lookup("glGetQueryiv"));
        start=reinterpret_cast<PFNGLBEGINQUERYPROC>(lookup("glBeginQuery"));
        end=reinterpret_cast<PFNGLENDQUERYPROC>(lookup("glEndQuery"));
        enable=reinterpret_cast<PFNGLENABLEIPROC>(lookup("glEnablei"));
        disable=reinterpret_cast<PFNGLDISABLEIPROC>(lookup("glDisablei"));
        setViewport=reinterpret_cast<PFNGLVIEWPORTINDEXEDFVPROC>(lookup("glViewportIndexedfv"));
        getFloat=reinterpret_cast<PFNGLGETFLOATI_VPROC>(lookup("glGetFloati_v"));
        getInteger64=reinterpret_cast<PFNGLGETINTEGER64I_VPROC>(lookup("glGetInteger64i_v"));
        copy=reinterpret_cast<PFNGLCOPYNAMEDBUFFERSUBDATAPROC>(lookup("glCopyNamedBufferSubData"));
        colorMask=reinterpret_cast<PFNGLCOLORMASKIPROC>(lookup("glColorMaski"));
        if (!getQuery || !start || !end || !enable || !disable || !setViewport || !getFloat ||
            !getInteger64 || !copy || !colorMask) throw std::runtime_error("missing geometry entry points");
        GLint blocks{};
        glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS,&blocks);
        if (!blocks) throw std::runtime_error("vertex SSBO unavailable");
        program=d.program(geometry::project,geometry::coverage,[](GLuint){});
    }
    GeometryCheck(const GeometryCheck&)=delete;
    GeometryCheck& operator=(const GeometryCheck&)=delete;

    bool submit(const live::Inputs& scene)
    {
        d.poll();
        if (pending.serial || scene.geometry.empty()) return false;
        GLint busy{};
        getQuery(GL_SAMPLES_PASSED,GL_CURRENT_QUERY,&busy);
        if (busy) return false;
        if (scene.geometry.size()>Mesh::drawBudget) throw std::invalid_argument("static draw budget");
        std::vector<arena::Mesh> meshes;
        std::vector<State> rows(1);
        rows.front().keys[2]=live::none;
        std::set<live::Index> sources;
        std::size_t nv=0,ni=0;
        for (const auto& mesh:scene.geometry)
        {
            const auto& draw=scene.draws.at(mesh.draw);
            nv+=mesh.positions.size();
            ni+=mesh.indices.size();
            if (!scene.staticSource(draw) || !scene.ready(draw) ||
                mesh.positions.size()!=draw.high-draw.low+1 || mesh.positions.size()>Mesh::maxVertices ||
                mesh.indices.size()!=draw.range.count || mesh.indices.size()>Mesh::maxIndices ||
                nv>Mesh::vertexBudget || ni>Mesh::indexBudget)
                throw std::invalid_argument("invalid static geometry range");
            sources.insert(draw.buffer);
            meshes.push_back({mesh.positions,mesh.indices});
            const auto& textures=draw.material.texture;
            const auto base=textures[0]==live::none ? textures[1] : textures[0];
            // Material lives in the corresponding immutable draw. Tint is
            // the diagnostic output, no viewer sampler or asset is bound.
            rows.push_back({scene.matrices.at(draw.model),scene.view,scene.projection,draw.material.base,
                            {mesh.draw,base,mesh.draw,draw.pass}});
        }
        const auto receipt=d.nextReceipt();
        const auto serial=receipt.serial;
        const auto* batch=cache.prepare(meshes,serial,d.completed());
        if (!batch) return false;
        if (!target.id) allocatePass();
        if (!d.ring->begin(d.completed())) { cache.cancel(); return false; }
        try
        {
            stage(*batch,rows,meshes,serial);
            auto& dst=d.get(target,Device::Type::texture);
            auto& shader=d.get(program,Device::Type::program);
            drawBatch(dst.fbo,shader.name,GLsizei(batch->commands.size()));
            d.timeline.submit();
            d.ring->seal(serial);
            cache.commit(serial);
            dst.version=dst.last=shader.last=serial;
            for (Handle h:{positions,elements,commands,table}) storage(h).last=serial;
            pending=receipt;
            result={scene.display,ni,0,meshes.size(),sources.size(),batch->hits,batch->shared,
                    batch->uploadBytes(),batch->compacted};
            return true;
        }
        catch (...)
        {
            // A partial copy can already have replaced resident bytes. Never
            // retry with the previous CPU cache or recycle the upload slot.
            d.faulted=true;
            throw;
        }
    }

    std::optional<Result> collect()
    {
        if (!pending.serial) return {};
        d.poll();
        if (d.completed()<pending.serial) return {};
        GLuint64 samples{};
        gl.GetQueryObjectui64v(query,GL_QUERY_RESULT,&samples);
        Device::check("live geometry coverage");
        pending={};
        result.samples=samples;
        return result;
    }

    std::optional<Result> close()
    {
        d.owner();
        if (pending.serial) d.wait(pending);
        auto last=collect();
        if (vao) gl.DeleteVertexArrays(1,&vao);
        if (query) gl.DeleteQueries(1,&query);
        for (Handle h:{positions,elements,commands,table,target,program}) if (h.id) d.retire(h);
        return last;
    }
};
} // namespace render::gl46
