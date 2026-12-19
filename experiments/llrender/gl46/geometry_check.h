// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include "../adapters/live_world.h"
#include "../proof/generated/window_geometry.inl"
#include <optional>

namespace render::gl46
{
// First bounded indexed submission from a live scene. Rasterize one complete
// range privately. Retire the upload with the same timeline as presentation.
// No CPU readback of geometry, textures, frame pixels or in-flight queries.
class GeometryCheck final
{
    Device& d;
    Api& gl;
    PFNGLGETQUERYIVPROC getQuery;
    PFNGLBEGINQUERYPROC start;
    PFNGLENDQUERYPROC end;
    PFNGLENABLEIPROC enable;
    PFNGLDISABLEIPROC disable;
    PFNGLVIEWPORTINDEXEDFVPROC setViewport;
    PFNGLGETFLOATI_VPROC getFloat;
    Handle program{}, target{};
    GLuint vao{}, query{};
    Receipt pending{};
    std::uint64_t source{};
    std::size_t count{};

public:
    struct Result { std::uint64_t display, indices, samples; };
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
        if (!getQuery || !start || !end || !enable || !disable || !setViewport || !getFloat)
            throw std::runtime_error("missing geometry entry points");
        program=d.program(geometry::project,geometry::coverage,[](GLuint){});
    }
    GeometryCheck(const GeometryCheck&)=delete;
    GeometryCheck& operator=(const GeometryCheck&)=delete;

    bool submit(const live::Inputs& scene)
    {
        d.poll();
        const auto& mesh=scene.canary;
        if (pending.serial || mesh.draw==live::none) return false;
        const auto& draw=scene.draws.at(mesh.draw);
        if (!scene.ready(draw) || draw.rigged || draw.material.mask ||
            mesh.positions.size()!=draw.high-draw.low+1 || mesh.positions.size()>live::Canary::maxVertices ||
            mesh.indices.size()!=draw.range.count || mesh.indices.size()>live::Canary::maxIndices ||
            std::any_of(mesh.indices.begin(),mesh.indices.end(),[&](auto i){ return i>=mesh.positions.size(); }))
            throw std::invalid_argument("invalid live geometry range");

        GLint busy{};
        getQuery(GL_SAMPLES_PASSED,GL_CURRENT_QUERY,&busy);
        if (busy) return false;
        if (!target.id)
        {
            target=d.image({256,144,Format::rgba8,true});
            gl.CreateVertexArrays(1,&vao);
            gl.GenQueries(1,&query);
            for (GLuint i=0;i<13;++i)
            {
                gl.EnableVertexArrayAttrib(vao,i);
                gl.VertexArrayAttribFormat(vao,i,4,GL_FLOAT,GL_FALSE,i ? (i-1)*16 : 0);
                gl.VertexArrayAttribBinding(vao,i,i ? 1 : 0);
            }
            gl.VertexArrayBindingDivisor(vao,1,1);
            gl.VertexArrayElementBuffer(vao,d.ring->buffer());
            Device::check("geometry layout");
        }
        constexpr live::Matrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        const std::array<live::Matrix,3> transform{
            draw.model==live::none ? identity : scene.matrices.at(draw.model),scene.view,scene.projection};
        auto& dst=d.get(target,Device::Type::texture);
        auto& shader=d.get(program,Device::Type::program);
        const auto receipt=d.nextReceipt();
        auto& ring=*d.ring;
        if (!ring.begin(d.completed())) return false;
        std::size_t vertices{}, indices{}, constants{};
        try
        {
            vertices=ring.push(mesh.positions.data(),mesh.positions.size()*sizeof(live::Vec4));
            indices=ring.push(mesh.indices.data(),mesh.indices.size()*sizeof(live::Index));
            constants=ring.push(transform.data(),sizeof(transform));
            d.lower(d.planner.step(receipt.serial,{
                {sync::Range::image(target.id),receipt.serial,sync::Stage::colorOutput,sync::Access::colorWrite}}));
        }
        catch (...) { ring.abort(); throw; }
        ring.publish(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT|GL_ELEMENT_ARRAY_BARRIER_BIT);
        gl.VertexArrayVertexBuffer(vao,0,ring.buffer(),vertices,sizeof(live::Vec4));
        gl.VertexArrayVertexBuffer(vao,1,ring.buffer(),constants,sizeof(transform));

        // This sparse check runs after the viewer flush. Restore every
        // binding we change, including the viewer's cached program and VAO.
        GLint previous{}, array{}, fbo{};
        GLfloat viewport[4]{};
        glGetIntegerv(GL_CURRENT_PROGRAM,&previous);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&array);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&fbo);
        getFloat(GL_VIEWPORT,0,viewport);
        const bool clip=glIsEnabled(GL_SCISSOR_TEST)!=0;
        if (clip) disable(GL_SCISSOR_TEST,0);
        constexpr GLenum flags[]={GL_CULL_FACE,GL_RASTERIZER_DISCARD,
            GL_PRIMITIVE_RESTART,GL_PRIMITIVE_RESTART_FIXED_INDEX,GL_SAMPLE_MASK,GL_SAMPLE_COVERAGE};
        std::array<GLboolean,std::size(flags)> enabled{};
        for (std::size_t i=0;i<enabled.size();++i)
            if ((enabled[i]=glIsEnabled(flags[i]))!=0) glDisable(flags[i]);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,dst.fbo);
        const GLfloat extent[]={0,0,GLfloat(dst.desc.width),GLfloat(dst.desc.height)};
        setViewport(0,extent);
        gl.BindVertexArray(vao);
        gl.UseProgram(shader.name);
        start(GL_SAMPLES_PASSED,query);
        glDrawElements(GL_TRIANGLES,GLsizei(mesh.indices.size()),GL_UNSIGNED_INT,reinterpret_cast<void*>(indices));
        end(GL_SAMPLES_PASSED);
        gl.UseProgram(previous);
        gl.BindVertexArray(array);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
        setViewport(0,viewport);
        if (clip) enable(GL_SCISSOR_TEST,0);
        for (std::size_t i=0;i<enabled.size();++i) if (enabled[i]) glEnable(flags[i]);
        Device::check("indexed live geometry");
        d.timeline.submit();
        ring.seal(receipt.serial);
        dst.version=dst.last=shader.last=receipt.serial;
        pending=receipt;
        source=scene.display;
        count=mesh.indices.size();
        return true;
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
        return Result{source,count,samples};
    }

    std::optional<Result> close()
    {
        d.owner();
        if (pending.serial) d.wait(pending);
        auto result=collect();
        if (vao) gl.DeleteVertexArrays(1,&vao);
        if (query) gl.DeleteQueries(1,&query);
        if (target.id) d.retire(target);
        d.retire(program);
        return result;
    }
};
} // namespace render::gl46
