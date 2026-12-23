// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../experiments/llrender/proof/generated/viewer_caster.inl"
#include <array>
#include <vector>

// The lighting program consumes this publication in the very next draw.
// Do not retain, or sample from, a previous light's six layers.
namespace llcomposite
{
struct Vertex
{
    std::array<float,3> position;
    std::array<float,2> uv;
    float mode,alpha,cutoff;
};
static_assert(sizeof(Vertex)==32);

struct Batch
{
    U32 texture,first,count;
};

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

struct Device
{
    static constexpr int pitch=544;
    struct Params
    {
        float light[4]{};
        float plane[4]{};
        float offsets[8][4]{};
    } data;
    static_assert(sizeof(Params)==160);
    GLuint raster=0,resolve=0,filter=0;
    GLuint fbo[2]{},vao[2]{},textures[2]{},buffers[4]{};

    static GLuint link(const char* vertex,const char* fragment)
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
                LL_WARNS("ProjectorShadows") << "Composite stage " << reason << LL_ENDL;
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
        LL_WARNS("ProjectorShadows") << "Composite link " << reason << LL_ENDL;
        glDeleteProgram(id);
        return 0;
    }

    bool init()
    {
        GLint samples=0;
        glGetIntegerv(GL_MAX_COLOR_TEXTURE_SAMPLES,&samples);
        if (samples<8) return false;
        raster=link(source::viewerCast,source::viewerOpacity);
        resolve=link(source::fill,source::viewerResolve);
        if (!raster || !resolve) return false;
        glCreateTextures(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,1,&textures[0]);
        glTextureStorage3DMultisample(textures[0],8,GL_RG8,pitch,pitch,6,GL_TRUE);
        glCreateTextures(GL_TEXTURE_2D_ARRAY,1,&textures[1]);
        glTextureStorage3D(textures[1],1,GL_RGBA16F,pitch,pitch,6);
        glTextureParameteri(textures[1],GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTextureParameteri(textures[1],GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glCreateFramebuffers(2,fbo);
        glCreateVertexArrays(2,vao);
        glCreateBuffers(4,buffers);
        constexpr U32 layers[]={0,1,2,3,4,5};
        glNamedBufferStorage(buffers[2],sizeof(layers),layers,0);
        for (int i=0;i<2;++i)
        {
            glNamedFramebufferTexture(fbo[i],GL_COLOR_ATTACHMENT0,textures[i],0);
            glNamedFramebufferDrawBuffer(fbo[i],GL_COLOR_ATTACHMENT0);
            if (glCheckNamedFramebufferStatus(fbo[i],GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
                return false;
            const GLuint loc=i ? 0u : 3u;
            glVertexArrayVertexBuffer(vao[i],1,buffers[2],0,sizeof(U32));
            glVertexArrayBindingDivisor(vao[i],1,1);
            glVertexArrayAttribBinding(vao[i],loc,1);
            glVertexArrayAttribIFormat(vao[i],loc,1,GL_UNSIGNED_INT,0);
            glEnableVertexArrayAttrib(vao[i],loc);
        }
        glVertexArrayVertexBuffer(vao[0],0,buffers[0],0,sizeof(Vertex));
        glVertexArrayElementBuffer(vao[0],buffers[1]);
        for (GLuint i=0;i<3;++i)
        {
            glVertexArrayAttribBinding(vao[0],i,0);
            glVertexArrayAttribFormat(vao[0],i,i==1?2:3,GL_FLOAT,GL_FALSE,i==0?0:i==1?12:20);
            glEnableVertexArrayAttrib(vao[0],i);
        }
        glCreateSamplers(1,&filter);
        glSamplerParameteri(filter,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glSamplerParameteri(filter,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glSamplerParameteri(filter,GL_TEXTURE_WRAP_S,GL_REPEAT);
        glSamplerParameteri(filter,GL_TEXTURE_WRAP_T,GL_REPEAT);
        GLint current=0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&current);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo[0]);
        glGetIntegerv(GL_SAMPLES,&samples);
        if (samples==8)
            for (int i=0;i<8;++i)
            {
                glGetMultisamplefv(GL_SAMPLE_POSITION,i,data.offsets[i]);
                data.offsets[i][0]-=.5f;
                data.offsets[i][1]-=.5f;
            }
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,current);
        return samples==8 && glGetError()==GL_NO_ERROR;
    }

    void upload(const std::vector<Vertex>& v,const std::vector<U32>& indices)
    {
        glNamedBufferData(buffers[0],v.size()*sizeof(Vertex),v.data(),GL_STREAM_DRAW);
        glNamedBufferData(buffers[1],indices.size()*sizeof(U32),indices.data(),GL_STREAM_DRAW);
    }

    bool draw(const std::vector<Batch>& batches)
    {
        {
            GLState state;
            glNamedBufferData(buffers[3],sizeof(data),&data,GL_STREAM_DRAW);
            glBindBufferBase(GL_UNIFORM_BUFFER,0,buffers[3]);
            glViewport(0,0,pitch,pitch);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo[0]);
            glBindVertexArray(vao[0]);
            glUseProgram(raster);
            glBindSampler(11,filter);
            glEnablei(GL_BLEND,0);
            glBlendEquationi(0,GL_MAX);
            constexpr GLfloat empty[4]{};
            glClearBufferfv(GL_COLOR,0,empty);
            for (const auto& batch:batches)
            {
                if (batch.texture) glBindTexture(GL_TEXTURE_2D,batch.texture);
                glDrawElementsInstanced(GL_TRIANGLES,GLsizei(batch.count),GL_UNSIGNED_INT,
                    reinterpret_cast<const void*>(sizeof(U32)*size_t(batch.first)),6);
            }
            glDisablei(GL_BLEND,0);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo[1]);
            glBindVertexArray(vao[1]);
            glUseProgram(resolve);
            glBindSampler(12,0);
            glBindTextureUnit(12,textures[0]);
            glDrawArraysInstanced(GL_TRIANGLES,0,3,6);
        }
        return glGetError()==GL_NO_ERROR;
    }

    bool startup()
    {
        if (!init()) return false;
        // Actual C++ binding and raster control before any world data. Draw
        // solid and unresolved patches, then prove departure clears both.
        data.light[2]=3;
        data.light[3]=9;
        data.plane[1]=.05f;
        std::vector<Vertex> v;
        std::vector<U32> indices;
        for (int side=0;side<2;++side)
        {
            for (int corner=0;corner<4;++corner)
                v.push_back({{float(side-1+(corner&1)),(corner&2)?1.f:-1.f,1.f},{},side?3.f:0.f,1,.5f});
            for (U32 j:{0,1,2,1,3,2}) indices.push_back(j+4*side);
        }
        upload(v,indices);
        const auto check=[&](int x,float blocked,float missing) {
            float values[4]{};
            glGetTextureSubImage(textures[1],0,x,272,0,1,1,1,GL_RGBA,GL_FLOAT,sizeof(values),values);
            return values[0]==blocked && values[1]==1.f && values[2]==missing;
        };
        return draw({{0,0,12}}) && check(222,1,0) && check(322,0,1) && draw({}) &&
               check(222,0,0) && check(322,0,0) && glGetError()==GL_NO_ERROR;
    }

    void release()
    {
        if (raster) glDeleteProgram(raster);
        if (resolve) glDeleteProgram(resolve);
        if (filter) glDeleteSamplers(1,&filter);
        glDeleteTextures(2,textures);
        glDeleteFramebuffers(2,fbo);
        glDeleteVertexArrays(2,vao);
        glDeleteBuffers(4,buffers);
        *this=Device{};
    }
};
}
