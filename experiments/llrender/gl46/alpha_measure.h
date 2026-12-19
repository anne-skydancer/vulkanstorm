// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include "../proof/generated/alpha_measure.inl"

namespace render::gl46
{
// Synchronous borrowing on the display context. The caller owns the four
// images and the bound three-attachment FBO for the duration of this call.
// No GL name or mutable viewer object is retained across draws.
class AlphaMeasure final
{
    Device& d;
    Handle shader;

    void validate(GLuint name)
    {
        auto& gl=d.gl;
        GLint uniforms{};
        gl.GetProgramiv(name,GL_ACTIVE_UNIFORMS,&uniforms);
        if (uniforms!=4) throw std::runtime_error("M5 measure sampler count");
        unsigned seen=0;
        for (GLuint i=0;i<4;++i)
        {
            GLchar key[128]{};
            GLenum type{};
            GLint count{},unit{};
            gl.GetActiveUniform(name,i,sizeof(key),nullptr,&count,&type,key);
            auto loc=gl.GetUniformLocation(name,key);
            if (loc<0 || count!=1) throw std::runtime_error("M5 measure uniform shape");
            gl.GetUniformiv(name,loc,&unit);
            if (unit<0 || unit>3 || type!=GLenum(unit==3 ? GL_SAMPLER_2D : GL_SAMPLER_2D_MULTISAMPLE))
                throw std::runtime_error("M5 measure sampler layout");
            seen|=1u<<unit;
        }
        if (seen!=15) throw std::runtime_error("M5 measure duplicate binding");
    }

public:
    explicit AlphaMeasure(Device& device):d(device)
    {
        shader=d.program(measure::triangle,measure::current,[this](GLuint name){ validate(name); });
    }
    AlphaMeasure(const AlphaMeasure&)=delete;
    AlphaMeasure& operator=(const AlphaMeasure&)=delete;

    // RGBA16F accumulated colour, RG16F transmission, D24 stochastic
    // depth (each eight samples), then the opaque scene depth at one sample.
    // The existing resolve owns viewport, colour masks and raster state.
    void draw(const std::array<GLuint,4>& inputs)
    {
        const auto next=d.nextReceipt();
        auto& pipeline=d.get(shader,Device::Type::program);
        for (auto name:inputs)
            if (!name) throw std::invalid_argument("M5 measure missing texture");
        auto& gl=d.gl;
        GLint active{},array{},program{};
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&array);
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        std::array<GLint,4> old{},sampler{};
        for (GLuint unit=0;unit<4;++unit)
        {
            gl.ActiveTexture(GL_TEXTURE0+unit);
            glGetIntegerv(unit==3 ? GL_TEXTURE_BINDING_2D : GL_TEXTURE_BINDING_2D_MULTISAMPLE,&old[unit]);
            gl.GetIntegeri_v(GL_SAMPLER_BINDING,unit,&sampler[unit]);
            if (sampler[unit]) gl.BindSampler(unit,0);
            gl.BindTextureUnit(unit,inputs[unit]);
        }
        gl.UseProgram(pipeline.name);
        gl.BindVertexArray(d.vao);
        glDrawArrays(GL_TRIANGLES,0,3);
        gl.BindVertexArray(array);
        gl.UseProgram(program);
        for (GLuint unit=0;unit<4;++unit)
        {
            // Binding zero with glBindTextureUnit would erase unrelated
            // targets on the same unit, breaking the viewer's state cache.
            if (old[unit]) gl.BindTextureUnit(unit,old[unit]);
            else
            {
                gl.ActiveTexture(GL_TEXTURE0+unit);
                glBindTexture(unit==3 ? GL_TEXTURE_2D : GL_TEXTURE_2D_MULTISAMPLE,0);
            }
            if (sampler[unit]) gl.BindSampler(unit,sampler[unit]);
        }
        gl.ActiveTexture(active);
        Device::check("M5 alpha measurement");
        // Share the next submission fence with the window (or geometry).
        // No per-resolve fence, readback or wait on the display thread.
        pipeline.last=next.serial;
    }

    void close()
    {
        d.owner();
        if (d.get(shader,Device::Type::program).last>d.timeline.submitted()) d.timeline.submit();
        d.retire(shader);
        shader={};
    }
};
} // namespace render::gl46
