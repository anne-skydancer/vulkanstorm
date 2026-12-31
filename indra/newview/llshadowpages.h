// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llshadowbacking.h"
#include "llimagegl.h"
#include "llprofiler.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
#if !LL_WINDOWS
#include "SDL2/SDL_video.h"
#endif

// Owned by the display-thread shadow pool. Texture names stay in the pool,
// which unbinds and deletes them at context shutdown. No GL in destructors.
class LLShadowPages : public llshadowpages::Backing
{
    using Rect = llprojectorpool::Rect;
    using Commit = void (APIENTRY *)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLboolean);
    Commit change;
    std::array<GLuint,4> names{};

    static void bind(GLuint name)
    {
        gGL.flush();
        auto* unit = gGL.getTexUnit(0);
        if (unit->getCurrTexture() == name) unit->unbind(unit->getCurrType());
        unit->bindManual(LLTexUnit::TT_TEXTURE,name);
    }

    bool map(GLuint texture, const Rect& r, bool on)
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector sparse page mapping");
        {
            LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector sparse texture bind");
            bind(texture);
        }
        // Keep driver time separate from binding, error checking and accounting.
        const auto update = [&]()
        {
            change(GL_TEXTURE_2D,0,r.x,r.y,0,r.size,r.size,1,on ? GL_TRUE : GL_FALSE);
        };
        if (on)
        {
            LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector driver page commit");
            update();
        }
        else
        {
            LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector driver page decommit");
            update();
        }
        const auto error = glGetError();
        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
        if (error == GL_NO_ERROR) return true;
        LL_WARNS_ONCE("ProjectorShadows") << "Sparse shadow backing error " << error << LL_ENDL;
        return false;
    }

    void account()
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector backing accounting");
        // Count actual committed pixels. The memory API accepts a rectangle
        // and a multiplicity. Flatten into 128-wide rows for exact totals.
        for (size_t i=0; i<names.size(); ++i)
        {
            bind(names[i]);
            LLImageGLMemory::free_tex_image(names[i]);
            LLImageGLMemory::alloc_tex_image_exact(128,rows(i),i<2 ? GL_R32F : GL_RGBA16,1);
        }
        gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);
    }

public:
    struct Motion
    {
        std::uint64_t examined=0, paired=0, inspected=0, unchanged=0, stable=0, possible=0, overlapped=0;
    } motion;

    LLShadowPages(U32 extent, U32 square, uint64_t budget, Commit proc, bool directPages = false)
        : Backing(extent,square,budget,directPages), change(proc) {}

    static std::unique_ptr<LLShadowPages> create(U32 size, bool single = false)
    {
#if defined(GL_ARB_sparse_texture)
        GLint count = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS,&count);
        bool supported = false;
        for (int i=0; i<count; ++i)
            if (!std::strcmp(reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS,i)),"GL_ARB_sparse_texture"))
                supported = true;
        if (!supported) return {};
#if LL_WINDOWS
        const auto proc = reinterpret_cast<Commit>(wglGetProcAddress("glTexPageCommitmentARB"));
#else
        const auto proc = reinterpret_cast<Commit>(SDL_GL_GetProcAddress("glTexPageCommitmentARB"));
#endif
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
                if (unit <= 0 || size % unit || llshadowpages::slab % unit || cell % unit) return {};
            }
        }
        if (limit < 16384 || glGetError() != GL_NO_ERROR) return {};
        // Bound combined depth + tint commitments, including the buddy
        // square. Leave at least half the reported VRAM for the rest of SL.
        const U64 budget = std::min<U64>(uint64_t(gGLManager.mVRAM)<<19, 8192ull<<20);
        auto result = std::make_unique<LLShadowPages>(limit>=32768 ? 32768u : 16384u,size,budget,proc,single);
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
            if (glGetError() != GL_NO_ERROR) return false;
        }
        return back({0,0,cell}); // one cell in reserve, and the proof that the driver gives memory
#else
        return false;
#endif
    }

    bool commit(const Rect& r, bool on)
    {
        const bool ok = changeSlab(r,on,[&](size_t i, const Rect& rect, bool enable) {
            return map(names[i],rect,enable);
        });
        account();
        return ok;
    }

    // Memory for a tile of the buddy square, before anything is copied or drawn into it.
    bool back(const Rect& r)
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector tile backing");
        const U32 before = cellsBacked();
        const bool ok = Backing::back(r,[&](size_t i, const Rect& rect, bool on) { return map(names[i],rect,on); });
        if (cellsBacked() != before) account();
        return ok;
    }

    template<class Tiles>
    void settle(Tiles tiles, double now)
    {
        if (Backing::settle(tiles,now,[&](size_t i, const Rect& rect, bool on) { return map(names[i],rect,on); })) account();
    }

    // Ordinary direct launches get an anonymous coverage audit. Accumulate
    // every frame so a one-frame gap survives until the next report.
    struct Coverage
    {
        U32 frames=0, bulbs=0, incomplete=0, requested=0, dense=0, missing=0, avatars=0, peak=0;
    } coverage;
};
