// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llshadowpagetable.h"
#include "llshadowdemand.h"
#include "llimagegl.h"
#include <cstring>

// Owned by the display-thread shadow pool. Texture names stay in the pool,
// which unbinds and deletes them at context shutdown. No GL in destructors.
class LLShadowPages : public llshadowpages::Table
{
    using Rect = llprojectorpool::Rect;
    using Commit = void (APIENTRY *)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLboolean);
    Commit change;
    std::array<GLuint,4> names{};
    std::vector<bool> reference;
    unsigned backed = 0;

    static void bind(GLuint name)
    {
        gGL.flush();
        auto* unit = gGL.getTexUnit(0);
        if (unit->getCurrTexture() == name) unit->unbind(unit->getCurrType());
        unit->bindManual(LLTexUnit::TT_TEXTURE,name);
    }

    bool map(GLuint texture, const Rect& r, bool on)
    {
        bind(texture);
        change(GL_TEXTURE_2D,0,r.x,r.y,0,r.size,r.size,1,on ? GL_TRUE : GL_FALSE);
        const auto error = glGetError();
        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
        if (error == GL_NO_ERROR) return true;
        LL_WARNS_ONCE("ProjectorShadows") << "Sparse shadow backing error " << error << LL_ENDL;
        return false;
    }

    void account()
    {
        // Count actual committed pixels. The memory API accepts a rectangle
        // and a multiplicity. Flatten into 128-wide rows for exact totals.
        const U32 rows = base*(base/128) + backed*llshadowpages::slab*(llshadowpages::slab/128);
        for (size_t i=0; i<names.size(); ++i)
        {
            bind(names[i]);
            LLImageGLMemory::free_tex_image(names[i]);
            LLImageGLMemory::alloc_tex_image_exact(128,rows,i<2 ? GL_R32F : GL_RGBA16,1);
        }
        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    }

public:
    llshadowranges::Pool ranges;
    llshadowdemand::Meter demand;
    struct Motion
    {
        std::uint64_t examined=0, paired=0, inspected=0, unchanged=0, stable=0, possible=0, overlapped=0;
    } motion;

    LLShadowPages(U32 extent, U32 square, uint64_t budget, Commit proc)
        : Table(extent,square,budget), change(proc) {}

    static std::unique_ptr<LLShadowPages> create(U32 size)
    {
#if LL_WINDOWS && defined(GL_ARB_sparse_texture)
        GLint count = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS,&count);
        bool supported = false;
        for (int i=0; i<count; ++i)
            if (!std::strcmp(reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS,i)),"GL_ARB_sparse_texture"))
                supported = true;
        if (!supported) return {};
        const auto proc = reinterpret_cast<Commit>(wglGetProcAddress("glTexPageCommitmentARB"));
        if (!proc) return {};
        GLint limit = 32768;
        for (GLenum key : {GL_MAX_SPARSE_TEXTURE_SIZE_ARB, GL_MAX_TEXTURE_SIZE,
                           GL_MAX_FRAMEBUFFER_WIDTH, GL_MAX_FRAMEBUFFER_HEIGHT})
        {
            GLint value = 0;
            glGetIntegerv(key,&value);
            limit = std::min(value,limit);
        }
        for (GLenum format : {GL_DEPTH_COMPONENT32F,GL_RGBA16})
        {
            for (GLenum key : {GL_VIRTUAL_PAGE_SIZE_X_ARB,GL_VIRTUAL_PAGE_SIZE_Y_ARB})
            {
                GLint unit = 0;
                glGetInternalformativ(GL_TEXTURE_2D,format,key,1,&unit);
                if (unit <= 0 || size % unit || llshadowpages::slab % unit) return {};
            }
        }
        if (limit < 16384 || glGetError() != GL_NO_ERROR) return {};
        // Bound combined depth + tint commitments, including the buddy
        // square. Leave at least half the reported VRAM for the rest of SL.
        const U64 budget = std::min<U64>(uint64_t(gGLManager.mVRAM)<<19, 8192ull<<20);
        auto result = std::make_unique<LLShadowPages>(limit>=32768 ? 32768u : 16384u,size,budget,proc);
        if (result->blocks.empty()) return {};
        return result;
#else
        return {};
#endif
    }

    bool allocate(U32& depth, U32& live, U32& tint, U32& liveTint)
    {
#if defined(GL_ARB_sparse_texture)
        glGenTextures(GLsizei(names.size()),names.data());
        depth=names[0]; live=names[1]; tint=names[2]; liveTint=names[3];
        for (size_t i=0; i<names.size(); ++i)
        {
            if (!names[i]) return false;
            bind(names[i]);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_SPARSE_ARB,GL_TRUE);
            GLint sparse = 0;
            glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_SPARSE_ARB,&sparse);
            if (sparse != GL_TRUE || glGetError() != GL_NO_ERROR) return false;
            glTexStorage2D(GL_TEXTURE_2D,1,i<2 ? GL_DEPTH_COMPONENT32F : GL_RGBA16,side,side);
            GLint levels = 0;
            glGetTexParameteriv(GL_TEXTURE_2D,GL_NUM_SPARSE_LEVELS_ARB,&levels);
            if (levels != 1) return false;
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,0);
            if (glGetError() != GL_NO_ERROR || !map(names[i],{0,0,base},true)) return false;
        }
        account();
        return true;
#else
        return false;
#endif
    }

    bool commit(const Rect& r, bool on)
    {
        for (size_t i=0; i<names.size(); ++i)
        {
            if (map(names[i],r,on)) continue;
            // A failed new commitment has no users. Retry only after a
            // fresh commitment of every plane. Failed releases remain
            // charged and quarantined until the texture is destroyed.
            if (on)
                for (size_t j=0; j<i; ++j) map(names[j],r,false);
            return false;
        }
        if (on) ++backed;
        else --backed;
        account();
        return true;
    }

    // The optional independent avatar replay must address the same texels.
    // Back only the currently committed slabs in its private depth texture.
    bool mirror(GLuint texture, bool fresh)
    {
        if (fresh || reference.empty())
        {
            reference.clear();
            if (!map(texture,{0,0,base},true)) return false;
            reference.resize(blocks.size());
        }
        for (size_t i=0; i<blocks.size(); ++i)
        {
            if (reference[i] == blocks[i].resident) continue;
            if (!map(texture,blocks[i].bounds,blocks[i].resident)) return false;
            reference[i] = blocks[i].resident;
        }
        return true;
    }

    U32 resident() const { return backed; }

    // Ordinary direct launches get an anonymous coverage audit. Accumulate
    // every frame so a one-frame gap survives until the next report.
    struct Coverage
    {
        U32 frames=0, bulbs=0, incomplete=0, requested=0, dense=0, missing=0, avatars=0, peak=0;
    } coverage;
};
