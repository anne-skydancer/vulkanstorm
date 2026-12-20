// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "m5_gbuffer.h"
#include "m5_mesh.h"
#include <cstdlib>
#include <cstring>
#include <vector>

namespace render_extract::m5
{
// Opt-in validation. Replay only the migrated draws, with the live program,
// material, matrices and skin already bound. Compare independent host/device
// targets at reduced resolution. No image, ID or reference escapes the pass.
class OpaqueComparison
{
    static constexpr GLsizei width=320,height=180,pixels=width*height;
    struct Side { GLuint fbo{},image[5]{}; };
    Side side[2]{};
    bool enabled{},packed{};
    unsigned draws{},kinds{},skinned{};

    void release() noexcept
    {
        for (auto& s:side)
        {
            glDeleteTextures(5,s.image);
            if (s.fbo) glDeleteFramebuffers(1,&s.fbo);
            s={};
        }
    }

    static bool canRead() noexcept
    {
        for (GLenum key:{GL_PIXEL_PACK_BUFFER_BINDING,GL_PIXEL_UNPACK_BUFFER_BINDING,
                         GL_PACK_ROW_LENGTH,GL_PACK_SKIP_ROWS,GL_PACK_SKIP_PIXELS,
                         GL_PACK_SWAP_BYTES,GL_UNPACK_ROW_LENGTH,GL_UNPACK_SKIP_ROWS,
                         GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SWAP_BYTES})
        {
            GLint value{};
            glGetIntegerv(key,&value);
            if (value) return false;
        }
        return true;
    }

public:
    OpaqueComparison()
    {
        char flag[4]{};
        size_t size{};
        enabled=!getenv_s(&size,flag,sizeof(flag),"VKSTORM_TEST_GBUFFER") && size==2 && flag[0]=='1';
    }

    bool active() const noexcept { return side[0].fbo!=0; }

    void begin(DeferredPass& pass) noexcept
    {
        if (!enabled || (pass.frames!=121 && pass.frames!=291 && pass.frames!=531)) return;
        if (!canRead() || !pass.verify()) { ++pass.different; return; }
        draws=kinds=skinned=0;
        const GLenum route[]={GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1,GL_COLOR_ATTACHMENT2,GL_COLOR_ATTACHMENT3};
        for (auto& s:side)
        {
            glCreateFramebuffers(1,&s.fbo);
            glCreateTextures(GL_TEXTURE_2D,pass.colors+1,s.image);
            for (unsigned i=0;i<=pass.colors;++i)
            {
                const bool depth=i==pass.colors;
                GLint format{};
                glGetTextureLevelParameteriv(depth ? pass.depth : pass.images[i],0,GL_TEXTURE_INTERNAL_FORMAT,&format);
                if (format==GL_RGBA) format=GL_RGBA8;
                if (format==GL_RGB) format=GL_RGB8;
                glTextureStorage2D(s.image[i],1,format,width,height);
                GLenum point=GL_COLOR_ATTACHMENT0+i;
                if (depth)
                {
                    packed=format==GL_DEPTH24_STENCIL8;
                    point=packed ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
                    const GLuint farDepth=0xffffff00u;
                    const GLfloat one=1.f;
                    if (packed) glClearTexImage(s.image[i],0,GL_DEPTH_STENCIL,GL_UNSIGNED_INT_24_8,&farDepth);
                    else glClearTexImage(s.image[i],0,GL_DEPTH_COMPONENT,GL_FLOAT,&one);
                }
                else glClearTexImage(s.image[i],0,GL_RGBA,GL_FLOAT,nullptr);
                glNamedFramebufferTexture(s.fbo,point,s.image[i],0);
            }
            glNamedFramebufferDrawBuffers(s.fbo,pass.colors,route);
            if (glCheckNamedFramebufferStatus(s.fbo,GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            {
                ++pass.different;
                release();
                return;
            }
        }
    }

    void replay(const DeferredPass& pass,LLVertexBuffer& vb,const LLDrawInfo& draw,
                const render::alpha_owned::Mesh& mesh,const render::alpha_submission::Command& cmd,
                GLuint vao,unsigned kind,bool rigged) noexcept
    {
        // A synchronous replay, before any subsequent VAO reconfiguration.
        glViewport(0,0,width,height);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,side[0].fbo);
        glBindVertexArray(vao);
        glDrawElementsBaseVertex(GL_TRIANGLES,GLsizei(cmd.count),
            cmd.indexBytes==2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT,
            reinterpret_cast<const void*>(std::uintptr_t(cmd.byteOffset()+mesh.indexOffset)),mesh.baseVertex);
        glBindVertexArray(mesh.restoreArray);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,side[1].fbo);
        vb.setBuffer();
        vb.drawRange(LLRender::TRIANGLES,draw.mStart,draw.mEnd,draw.mCount,draw.mOffset);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,pass.fbo);
        glViewport(0,0,pass.width,pass.height);
        ++draws;
        kinds|=1u<<kind;
        skinned+=rigged;
    }

    void finish(DeferredPass& pass) noexcept
    {
        if (!active()) return;
        if (!canRead()) { ++pass.different; release(); return; }
        try
        {
            std::vector<GLuint> data[2];
            for (auto& v:data) v.resize(4*pixels);
            unsigned changed=0,covered=0;
            for (unsigned i=0;i<=pass.colors;++i)
            {
                const bool depth=i==pass.colors;
                const GLenum format=depth ? (packed ? GL_DEPTH_STENCIL : GL_DEPTH_COMPONENT) : GL_RGBA;
                const GLenum type=depth ? (packed ? GL_UNSIGNED_INT_24_8 : GL_UNSIGNED_INT) : GL_FLOAT;
                const unsigned words=depth ? 1 : 4;
                for (unsigned j=0;j<2;++j)
                    glGetTextureImage(side[j].image[i],0,format,type,GLsizei(words*pixels*sizeof(GLuint)),data[j].data());
                for (unsigned p=0;p<pixels;++p)
                {
                    changed+=std::memcmp(data[0].data()+words*p,data[1].data()+words*p,words*sizeof(GLuint))!=0;
                    if (depth) covered+=(data[0][p]>>8)!=0xffffffu;
                }
            }
            if (changed || !pass.verify()) ++pass.different;
            LL_INFOS("Window") << "M5 paired G-buffer draws=" << draws << " families=" << kinds
                << " rigged=" << skinned << " colors=" << pass.colors << " packed=" << int(packed)
                << " covered=" << covered << " different=" << changed << LL_ENDL;
        }
        catch (...) { ++pass.different; }
        release();
    }
};
}
