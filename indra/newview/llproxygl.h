// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>

// OpenGL helpers of the separate avatar shadow pass (llproxypass.h).
namespace llproxy
{
// Saves the OpenGL state the pass changes and restores it when it goes out of scope.
struct GLState
{
    GLint fbo,viewport[4],vao,program,active,tex,ms,ubo,uniform;
    GLint sampler,msSampler,rgb,alpha;
    GLint64 start,size;
    GLboolean blend,colour[4];
    static constexpr GLenum switches[]={GL_DEPTH_TEST,GL_SCISSOR_TEST,GL_CULL_FACE,GL_STENCIL_TEST,
        GL_SAMPLE_ALPHA_TO_COVERAGE,GL_SAMPLE_COVERAGE,GL_SAMPLE_MASK,GL_DEPTH_CLAMP,GL_DITHER,GL_MULTISAMPLE};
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
        glGetIntegeri_v(GL_SAMPLER_BINDING,11,&sampler);
        glGetIntegeri_v(GL_SAMPLER_BINDING,12,&msSampler);
        glActiveTexture(GL_TEXTURE12);
        glGetIntegerv(GL_TEXTURE_BINDING_2D_MULTISAMPLE_ARRAY,&ms);
        glActiveTexture(GL_TEXTURE11);
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&tex);
        glGetIntegeri_v(GL_BLEND_EQUATION_RGB,0,&rgb);
        glGetIntegeri_v(GL_BLEND_EQUATION_ALPHA,0,&alpha);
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
        glBindSampler(11,sampler);
        glBindSampler(12,msSampler);
        glActiveTexture(GL_TEXTURE12);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,ms);
        glActiveTexture(GL_TEXTURE11);
        glBindTexture(GL_TEXTURE_2D,tex);
        glActiveTexture(active);
        for (size_t i=0;i<std::size(switches);++i)
        {
            if (prior[i]) glEnable(switches[i]);
            else glDisable(switches[i]);
        }
        glBlendEquationSeparatei(0,rgb,alpha);
        if (blend) glEnablei(GL_BLEND,0);
        else glDisablei(GL_BLEND,0);
        glColorMaski(0,colour[0],colour[1],colour[2],colour[3]);
    }
};

// Compile and link one program from two sources. 0 on failure, with the reason in the log.
inline GLuint linkProgram(const char* vertex,const char* fragment)
{
    GLuint id=glCreateProgram();
    for (GLenum stage:{GL_VERTEX_SHADER,GL_FRAGMENT_SHADER})
    {
        GLuint object=glCreateShader(stage);
        glShaderSource(object,1,stage==GL_VERTEX_SHADER ? &vertex : &fragment,nullptr);
        glCompileShader(object);
        GLint compiled=0;
        glGetShaderiv(object,GL_COMPILE_STATUS,&compiled);
        if (!compiled)
        {
            char reason[1024]{};
            glGetShaderInfoLog(object,sizeof(reason),nullptr,reason);
            LL_WARNS("ProjectorShadows") << "Avatar shadow pass shader stage " << reason << LL_ENDL;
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
    LL_WARNS("ProjectorShadows") << "Avatar shadow pass shader link " << reason << LL_ENDL;
    glDeleteProgram(id);
    return 0;
}
}
