// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include "../proof/generated/alpha_measure.inl"

namespace render::gl46
{
// A transient borrow of units 0..3. LLTexUnit tracks only one current
// target per unit, while GL can hold several. Save exactly the targets
// we replace and restore them before handing control back to LLRender.
class AlphaInputs final
{
    Api& gl;
    std::array<GLuint,4> old{}, samplers{};
    bool hasSampler{}, hasEmpty{};
    GLint active{};

public:
    AlphaInputs(Api& api,const std::array<GLuint,4>& names):gl(api)
    {
        for (auto name:names)
            if (!name) throw std::invalid_argument("M5 measure missing texture");
        for (GLuint i=0;i<4;++i)
        {
            GLint image{}, sampler{};
            gl.GetIntegeri_v(i==3 ? GL_TEXTURE_BINDING_2D : GL_TEXTURE_BINDING_2D_MULTISAMPLE,i,&image);
            gl.GetIntegeri_v(GL_SAMPLER_BINDING,i,&sampler);
            old[i]=GLuint(image);
            samplers[i]=GLuint(sampler);
            hasEmpty|=image==0;
            hasSampler|=sampler!=0;
        }
        if (hasEmpty) glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        if (hasSampler) gl.BindSamplers(0,4,nullptr);
        gl.BindTextures(0,4,names.data());
    }
    AlphaInputs(const AlphaInputs&)=delete;
    AlphaInputs& operator=(const AlphaInputs&)=delete;

    ~AlphaInputs()
    {
        if (!hasEmpty) gl.BindTextures(0,4,old.data());
        else
        {
            // Both BindTextures and BindTextureUnit clear ALL targets on
            // a zero name. Only glBindTexture(target,0) is target-specific.
            for (GLuint i=0;i<4;++i)
                if (old[i]) gl.BindTextureUnit(i,old[i]);
                else
                {
                    gl.ActiveTexture(GL_TEXTURE0+i);
                    glBindTexture(i==3 ? GL_TEXTURE_2D : GL_TEXTURE_2D_MULTISAMPLE,0);
                }
            gl.ActiveTexture(active);
        }
        if (hasSampler) gl.BindSamplers(0,4,samplers.data());
    }
};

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
        auto& gl=d.gl;
        GLint array{},program{};
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&array);
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        {
            AlphaInputs borrowed(gl,inputs);
            gl.UseProgram(pipeline.name);
            gl.BindVertexArray(d.vao);
            glDrawArrays(GL_TRIANGLES,0,3);
            gl.BindVertexArray(array);
            gl.UseProgram(program);
        }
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
