// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llshadowpagetable.h"
#include "llimagegl.h"
#include "llgeometryplatform.h"
#if LL_HAS_GL46_DEVICE
#include "llgl46entry.h"
#endif
#include <cstring>

// One virtual allocation per lamp. The six faces share one depth image.
// The page table also runs on hardware that only supports dense storage.
namespace llshadowpages
{
struct Atlas
{
    using Commit = void (APIENTRY *)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLboolean);
    GLuint depth = 0, fbo = 0;
    Commit change = nullptr;
    std::unique_ptr<Table> table;
    U32 committed = 0;

    static Commit sparse(U32 extent)
    {
#if LL_HAS_GL46_DEVICE && defined(GL_ARB_sparse_texture)
        GLint count = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &count);
        bool supported = false;
        for (GLint i=0; i<count; ++i)
            if (std::strcmp(reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS,i)), "GL_ARB_sparse_texture")==0)
                supported = true;
        if (!supported) return nullptr;
        GLint limit = 0;
        glGetIntegerv(GL_MAX_SPARSE_TEXTURE_SIZE_ARB, &limit);
        if (limit < GLint(extent)) return nullptr;
        for (GLenum key : {GL_VIRTUAL_PAGE_SIZE_X_ARB, GL_VIRTUAL_PAGE_SIZE_Y_ARB})
        {
            GLint unit = 0;
            glGetInternalformativ(GL_TEXTURE_2D,GL_DEPTH_COMPONENT32F,key,1,&unit);
            if (unit <= 0 || slab % unit) return nullptr;
        }
        // The extension, page dimensions and current-context entry point
        // must all be available. A missing procedure keeps the dense atlas.
#if LL_WINDOWS
        const auto commit = wglGetProcAddress("glTexPageCommitmentARB");
        if (!LL_GL46_ENTRY(commit)) return nullptr;
#else
        const auto commit = SDL_GL_GetProcAddress("glTexPageCommitmentARB");
#endif
        return reinterpret_cast<Commit>(commit);
#else
        return nullptr;
#endif
    }

    bool map(const Rect& r, bool on)
    {
        if (!change) return true;
        auto* unit = gGL.getTexUnit(0);
        unit->bindManual(LLTexUnit::TT_TEXTURE,depth);
        change(GL_TEXTURE_2D,0,r.x,r.y,0,r.size,r.size,1,on ? GL_TRUE : GL_FALSE);
        const bool ok = glGetError()==GL_NO_ERROR;
        if (ok)
        {
            if (committed) LLImageGLMemory::free_tex_image(depth);
            if (on) ++committed;
            else --committed;
            if (committed) LLImageGLMemory::alloc_tex_image_exact(slab,slab,GL_R32F,committed);
        }
        unit->unbind(LLTexUnit::TT_TEXTURE);
        return ok;
    }

    bool init(bool trySparse)
    {
        // One D32F layer. Cap committed storage to 1/8 VRAM and at most
        // 256 lamps. The dense fallback reserves at most 16 slabs.
        const U32 limit = U32(std::max(0,gGLManager.mGLMaxTextureSize));
        const U32 extent = std::min(10u,limit/slab)*slab;
        if (!extent) return false;
        change = trySparse ? sparse(extent) : nullptr;
        if (trySparse && !change) return false;
        const U64 budget = std::min<U64>(96*bytes,std::max<U64>(bytes,U64(gGLManager.mVRAM)<<17));
        const U32 dense = std::min(4u,U32(std::sqrt(double(budget/bytes))))*slab;
        const U32 side = change ? extent : std::min(extent,dense);
        table=std::make_unique<Table>(side,0,budget);
        if (table->blocks.empty()) return false;
        glCreateTextures(GL_TEXTURE_2D,1,&depth);
        if (!depth) return false;
#if LL_HAS_GL46_DEVICE && defined(GL_ARB_sparse_texture)
        if (change) glTextureParameteri(depth,GL_TEXTURE_SPARSE_ARB,GL_TRUE);
#endif
        glTextureStorage2D(depth,1,GL_DEPTH_COMPONENT32F,side,side);
        glTextureParameteri(depth,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTextureParameteri(depth,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTextureParameteri(depth,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTextureParameteri(depth,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glCreateFramebuffers(1,&fbo);
        glNamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,depth,0);
        glNamedFramebufferDrawBuffer(fbo,GL_NONE);
        glNamedFramebufferReadBuffer(fbo,GL_NONE);
        if (glGetError()!=GL_NO_ERROR || !fbo ||
            glCheckNamedFramebufferStatus(fbo,GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            return false;
        if (!change)
        {
            gGL.getTexUnit(0)->bindManual(LLTexUnit::TT_TEXTURE,depth);
            LLImageGLMemory::alloc_tex_image_exact(side,side,GL_R32F,1);
            gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
            committed = 1;
        }
        return true;
    }

    void unbind() const
    {
        if (!depth) return;
        for (U32 i=0; i<LL_NUM_TEXTURE_LAYERS; ++i)
        {
            LLTexUnit* unit=gGL.getTexUnit(i);
            if (unit && unit->getCurrTexture()==depth) unit->unbind(unit->getCurrType());
        }
    }

    void release()
    {
        unbind();
        if (committed) LLImageGLMemory::free_tex_image(depth);
        if (fbo) glDeleteFramebuffers(1,&fbo);
        if (depth) glDeleteTextures(1,&depth);
        table.reset();
        depth=fbo=committed=0;
        change=nullptr;
    }

    bool take(Group& pages)
    {
        return table->take(6,llprojectorpool::kCellGuard,pages,
            [this](const Rect& r,bool on){return map(r,on);});
    }
    void trim()
    {
        if (table) table->trim([this](const Rect& r,bool on){return map(r,on);});
    }
};
}
