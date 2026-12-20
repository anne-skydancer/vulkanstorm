// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "m5_opaque.h"
#include "llrendertarget.h"
#include "llglslshader.h"
#include <cstdint>

namespace render_extract::m5
{
// A synchronous, borrowed set of outputs. Only the original target may
// publish these textures to lighting. Never clear, reattach or copy depth
// between the optional prepass and the last deferred pool.
struct DeferredPass
{
    using Id=std::uint64_t;
    LLRenderTarget* target{};
    GLuint fbo{},depth{},images[4]{};
    unsigned width{},height{},colors{};
    Id display{},frames{},rejected{},attempts{},issued{},family[5]{},rigged{},animated{},wide{};
    Id pages{},relocated{},indices{},checks{},different{},targets{},invalid{};
    Id sampled[5][2]{},previous[5][2]{};

    bool current() const noexcept
    {
        return target && LLRenderTarget::getCurrentBoundTarget()==target && LLRenderTarget::sCurFBO==fbo &&
            LLRenderTarget::sCurResX==width && LLRenderTarget::sCurResY==height &&
            target->getDepth()==depth && target->getNumTextures()==colors;
    }

    bool verify() const noexcept
    {
        GLint bound{},viewport[4]{};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&bound);
        glGetIntegerv(GL_VIEWPORT,viewport);
        if (GLuint(bound)!=fbo || viewport[0] || viewport[1] ||
            GLuint(viewport[2])!=width || GLuint(viewport[3])!=height) return false;
        auto attached=[](GLenum point,GLuint image)
        {
            GLint name{};
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER,point,
                GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,&name);
            return image && GLuint(name)==image;
        };
        for (unsigned i=0;i<colors;++i)
        {
            GLint route{};
            glGetIntegerv(GL_DRAW_BUFFER0+i,&route);
            if (GLuint(route)!=GL_COLOR_ATTACHMENT0+i || !attached(GL_COLOR_ATTACHMENT0+i,images[i]))
                return false;
        }
        return attached(GL_DEPTH_ATTACHMENT,depth);
    }

    bool enter(LLRenderTarget& rt,Id id) noexcept
    {
        const auto n=rt.getNumTextures();
        if (!id || !rt.getDepth() || !LLRenderTarget::sCurFBO ||
            !rt.getWidth() || !rt.getHeight() || (n!=3 && n!=4))
        {
            ++rejected;
            return false;
        }
        target=&rt;
        display=id;
        const bool changed=fbo!=LLRenderTarget::sCurFBO || depth!=rt.getDepth() ||
            width!=rt.getWidth() || height!=rt.getHeight() || colors!=n;
        fbo=LLRenderTarget::sCurFBO;
        depth=rt.getDepth();
        width=rt.getWidth();
        height=rt.getHeight();
        colors=n;
        bool check=changed || frames%300==0;
        for (unsigned i=0;i<n;++i)
        {
            const auto image=rt.getTexture(i);
            check|=images[i]!=image;
            images[i]=image;
        }
        if (!current() || (check && !verify()))
        {
            target=nullptr;
            fbo=0;
            ++rejected;
            return false;
        }
        targets+=check;
        ++frames;
        return true;
    }

    bool audit(unsigned kind,bool skinned) noexcept
    {
        auto& last=previous[kind][skinned];
        auto& count=sampled[kind][skinned];
        if (count>=12 || last==display || (last && display%71)) return false;
        last=display;
        ++count;
        return true;
    }

    void report() const
    {
        LL_INFOS("Window") << "M5 opaque closed frames=" << frames << " rejected=" << rejected
            << " attempts=" << attempts << " issued=" << issued << " fallback=" << attempts-issued-invalid
            << " simple=" << family[0] << " mask=" << family[1] << " pbr=" << family[2]
            << " material=" << family[3] << " bump=" << family[4] << " rigged=" << rigged
            << " animated=" << animated << " wide=" << wide << " pages=" << pages
            << " relocated=" << relocated << " indices=" << indices << " checks=" << checks
            << " different=" << different << " targets=" << targets << " colors=" << colors
            << " invalid=" << invalid << LL_ENDL;
    }
};
}
