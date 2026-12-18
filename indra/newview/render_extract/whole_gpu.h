// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "whole_shader.h"
#include <array>
#include <cstdint>
#include <ostream>
#include <vector>

// The only writes are to private textures and SSBOs. GL state is restored
// before returning to the viewer. Fences protect each pending display.
namespace render_extract
{
struct WholeHeader
{
    std::uint32_t display=0,frame=0,width=0,height=0,pixels=0,opaque=0,alpha=0;
    std::uint32_t candidates=0,refreshed=0,measured=0,skipped=0,ran=0,waiting=0,capped=0;
    std::uint32_t outside=0,ambient=0;
    float elapsed=0,facing=-2,lowX=-1,lowY=-1,highX=-1,highY=-1,span=-1,reserved=0;
};
static_assert(sizeof(WholeHeader)==96);

struct WholeGpu
{
    static constexpr int slots=4;
    struct Slot
    {
        GLuint buffer=0;
        GLsync done=nullptr;
        WholeHeader header;
    };
    std::array<Slot,slots> ring{};
    std::ostream* sink=nullptr;
    std::uint64_t recorded=8;
    bool full=false;
    unsigned front=0,queued=0;
    int w=0,h=0;
    GLuint program=0,sampler=0,fbo=0;
    std::array<GLuint,4> colour{}; // main pre, post and paired live, fresh lamp sums
    std::vector<std::uint32_t> payload;

    void drain(bool all)
    {
        while (queued)
        {
            auto& item=ring[front];
            if (item.done)
            {
                if (!all && queued<slots && glClientWaitSync(item.done,0,0)==GL_TIMEOUT_EXPIRED) break;
                glDeleteSync(item.done);
                item.done=nullptr;
            }
            // Blocking read only on a full ring, shutdown or a failed fence.
            std::uint32_t counts[4]{};
            glGetNamedBufferSubData(item.buffer,0,sizeof(counts),counts);
            auto& row=item.header;
            row.pixels=counts[0]; row.outside=counts[1]; row.ambient=counts[2];
            const auto need=sizeof(row)+16ull*row.pixels;
            if (recorded+need>(16ull<<30)) full=true;
            if (!full && sink && sink->good() && row.pixels<=row.width*row.height &&
                row.outside==row.width*row.height-row.pixels)
            {
                payload.resize(size_t(row.pixels)*4);
                const auto bytes=static_cast<std::streamsize>(payload.size()*4);
                if (bytes) glGetNamedBufferSubData(item.buffer,16,bytes,payload.data());
                sink->write(reinterpret_cast<const char*>(&row),sizeof(row));
                if (bytes) sink->write(reinterpret_cast<const char*>(payload.data()),bytes);
                recorded+=need;
            }
            front=(front+1)%slots;
            --queued;
        }
        if (!queued) sink=nullptr;
    }

    void release()
    {
        drain(true);
        if (program) glDeleteProgram(program);
        if (sampler) glDeleteSamplers(1,&sampler);
        if (fbo) glDeleteFramebuffers(1,&fbo);
        if (colour[0]) glDeleteTextures(4,colour.data());
        for (auto& item:ring)
        {
            if (item.buffer) glDeleteBuffers(1,&item.buffer);
            item.buffer=0;
        }
        front=0; w=h=0; program=sampler=fbo=0;
        colour.fill(0);
    }

    bool prepare(int width,int height,GLuint texture)
    {
        if (full || !texture || width<1 || height<1 || width>8192 || height>8192 ||
            width*height>4194304) return false;
        GLint format=0;
        glGetTextureLevelParameteriv(texture,0,GL_TEXTURE_INTERNAL_FORMAT,&format);
        if (format!=GL_RGBA16F) return false;
        if (w!=width || h!=height)
        {
            release();
            auto shader=glCreateShader(GL_COMPUTE_SHADER);
            glShaderSource(shader,1,&wholeShader,nullptr);
            glCompileShader(shader);
            program=glCreateProgram();
            glAttachShader(program,shader);
            glLinkProgram(program);
            glDeleteShader(shader);
            GLint linked=0;
            glGetProgramiv(program,GL_LINK_STATUS,&linked);
            if (!linked) { release(); return false; }
            glCreateSamplers(1,&sampler);
            glSamplerParameteri(sampler,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glSamplerParameteri(sampler,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glCreateFramebuffers(1,&fbo);
            glCreateTextures(GL_TEXTURE_2D,4,colour.data());
            for (auto tex:colour) glTextureStorage2D(tex,1,GL_RGBA16F,width,height);
            glNamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,colour[2],0);
            if (glCheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            { release(); return false; }
            for (auto& item:ring)
            {
                glCreateBuffers(1,&item.buffer);
                glNamedBufferStorage(item.buffer,GLsizeiptr(width*height+1)*16,nullptr,GL_DYNAMIC_STORAGE_BIT);
            }
            w=width; h=height;
        }
        glCopyImageSubData(texture,GL_TEXTURE_2D,0,0,0,0,colour[0],GL_TEXTURE_2D,0,0,0,0,w,h,1);
        for (int i=2;i<=3;++i) glClearTexImage(colour[i],0,GL_RGBA,GL_FLOAT,nullptr);
        return true;
    }

    template<class Draw>
    bool compare(int unit,GLuint live,GLuint fresh,Draw draw)
    {
        if (!fbo || unit<0 || !live || !fresh) return false;
        GLint target=0,bound=0,depth=0;
        glGetIntegeri_v(GL_TEXTURE_BINDING_2D,unit,&bound);
        if (GLuint(bound)!=live) return false;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&target);
        if (glIsEnabled(GL_DEPTH_TEST))
        {
            GLint writable=0,kind=0;
            glGetIntegerv(GL_DEPTH_WRITEMASK,&writable);
            if (writable || !target) return false;
            glGetNamedFramebufferAttachmentParameteriv(target,GL_DEPTH_ATTACHMENT,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE,&kind);
            if (kind!=GL_TEXTURE) return false;
            glGetNamedFramebufferAttachmentParameteriv(target,GL_DEPTH_ATTACHMENT,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,&depth);
            glNamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,depth,0);
            if (glCheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            {
                glNamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,0,0);
                return false;
            }
        }
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
        for (int i=0;i<2;++i)
        {
            glNamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,colour[2+i],0);
            glBindTextureUnit(unit,i?fresh:live);
            draw();
        }
        glBindTextureUnit(unit,live);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,target);
        if (depth) glNamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,0,0);
        return true;
    }

    void post(GLuint texture)
    {
        glCopyImageSubData(texture,GL_TEXTURE_2D,0,0,0,0,colour[1],GL_TEXTURE_2D,0,0,0,0,w,h,1);
    }

    void submit(std::ostream& out,WholeHeader row,GLuint finalTexture,GLuint sceneDepth,GLuint ownDepth,GLuint alpha)
    {
        if (!program || !sceneDepth || !ownDepth || !alpha || !finalTexture || !out.good()) return;
        drain(false);
        if (sink && sink!=&out) drain(true);
        auto& item=ring[(front+queued)%slots];
        row.width=w; row.height=h;
        item.header=row;
        sink=&out;
        GLint oldProgram=0,active=0,storage=0,base=0;
        GLint64 start=0,bytes=0;
        glGetIntegerv(GL_CURRENT_PROGRAM,&oldProgram);
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&storage);
        glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,8,&base);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,8,&start);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,8,&bytes);
        const GLuint inputs[]={colour[0],colour[1],colour[2],colour[3],finalTexture,sceneDepth,ownDepth,alpha};
        GLint tex[8]{},oldSampler[8]{};
        for (int i=0;i<8;++i)
        {
            glGetIntegeri_v(GL_TEXTURE_BINDING_2D,i,&tex[i]);
            glGetIntegeri_v(GL_SAMPLER_BINDING,i,&oldSampler[i]);
            glActiveTexture(GL_TEXTURE0+i);
            glBindTexture(GL_TEXTURE_2D,inputs[i]);
            glBindSampler(i,sampler);
        }
        glUseProgram(program);
        std::uint32_t zero[4]{};
        glNamedBufferSubData(item.buffer,0,16,zero);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER,8,item.buffer);
        glDispatchCompute((w+15)/16,(h+15)/16,1);
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        item.done=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
        ++queued;
        if (base && bytes>0) glBindBufferRange(GL_SHADER_STORAGE_BUFFER,8,base,start,bytes);
        else glBindBufferBase(GL_SHADER_STORAGE_BUFFER,8,base);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,storage);
        glUseProgram(oldProgram);
        for (int i=0;i<8;++i)
        {
            glActiveTexture(GL_TEXTURE0+i);
            glBindTexture(GL_TEXTURE_2D,tex[i]);
            glBindSampler(i,oldSampler[i]);
        }
        glActiveTexture(active);
    }
};
} // namespace render_extract
