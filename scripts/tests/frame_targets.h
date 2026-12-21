// SPDX-License-Identifier: GPL-3.0-or-later
// Included in the 4.6 core fixture after the geometry device has shut down.
#pragma once
#include "../../indra/llrender/llframeplan.h"

#define glCreateTextures api->CreateTextures
#define glTextureStorage2D api->TextureStorage2D
#define glTextureParameteri api->TextureParameteri
#define glCreateFramebuffers api->CreateFramebuffers
#define glNamedFramebufferTexture api->NamedFramebufferTexture
#define glNamedFramebufferDrawBuffers api->NamedFramebufferDrawBuffers
#define glCheckNamedFramebufferStatus api->CheckNamedFramebufferStatus
#define glDeleteFramebuffers api->DeleteFramebuffers
#include "../../indra/llrender/llframegl.h"
#undef glCreateTextures
#undef glTextureStorage2D
#undef glTextureParameteri
#undef glCreateFramebuffers
#undef glNamedFramebufferTexture
#undef glNamedFramebufferDrawBuffers
#undef glCheckNamedFramebufferStatus
#undef glDeleteFramebuffers

namespace frame_test
{
struct Order
{
    std::string log;
    void begin(bool wire) { log += wire ? 'W' : 'B'; }
    void depth() { log += 'D'; }
    void geometry(llframe::View v) { log += v == llframe::View::Probe ? 'P' : 'G'; }
    void unbind() { log += 'U'; }
    void end() { log += 'E'; }
    void light() { log += 'L'; }
};

static void run()
{
    using llframe::View;
    for (auto v : {View::Display, View::Snapshot, View::Probe})
    for (unsigned flags = 0; flags < 16; ++flags)
    {
        Order order;
        llframe::Plan{v, bool(flags&1), bool(flags&2), bool(flags&4), bool(flags&8)}.execute(order);
        std::string expected = flags&1 ? "W" : "B";
        if (v == View::Probe) expected += flags&2 ? "PE" : "E";
        else expected += !(flags&2) ? "UE" : flags&4 ? "DGUE" : "GUE";
        if (flags&8) expected += 'L';
        check(order.log == expected);
    }

    check(!llgeometry::available() && llframe::gl46::supported());
    auto storage = api->TextureStorage2D;
    api->TextureStorage2D = nullptr;
    check(!llframe::gl46::supported());
    api->TextureStorage2D = storage;
    const GLuint draw = state(GL_DRAW_FRAMEBUFFER_BINDING);
    const GLuint read = state(GL_READ_FRAMEBUFFER_BINDING);
    const GLuint oldTex = state(GL_TEXTURE_BINDING_2D);
    GLdouble oldClear{};
    glGetDoublev(GL_DEPTH_CLEAR_VALUE, &oldClear);
    for (int w : {1, 13, 64})
    for (bool hdr : {false,true})
    for (int n : {3,4})
    {
        const GLenum formats[] = { GL_RGBA8, GL_RGBA8, GLenum(hdr ? GL_RGBA16 : GL_RGB10_A2),
                                   GLenum(hdr ? GL_RGB16F : GL_RGB8) };
        GLuint depth{}, fbo{}, lit{};
        {
            llframe::gl46::Pending pair;
            check(!pair.create(w,0,formats,n) && !pair.create(w,7,formats,2));
            check(pair.create(w,7,formats,n) && !pair.create(w,7,formats,n));
            check(draw == state(GL_DRAW_FRAMEBUFFER_BINDING) && read == state(GL_READ_FRAMEBUFFER_BINDING));
            check(oldTex == state(GL_TEXTURE_BINDING_2D));
            depth = pair.depth();
            fbo = pair.geometry();
            lit = pair.lighting();
            api->BindFramebuffer(GL_FRAMEBUFFER,fbo);
            for (int i = 0; i < n; ++i)
            {
                GLint format{}, filter{}, wrap{}, immutable{};
                auto name = pair.colors()[i];
                api->GetTextureLevelParameteriv(name,0,GL_TEXTURE_INTERNAL_FORMAT,&format);
                api->GetTextureParameteriv(name,GL_TEXTURE_MIN_FILTER,&filter);
                api->GetTextureParameteriv(name,GL_TEXTURE_WRAP_T,&wrap);
                api->GetTextureParameteriv(name,GL_TEXTURE_IMMUTABLE_FORMAT,&immutable);
                check(immutable && GLenum(format)==formats[i] && wrap==GL_MIRRORED_REPEAT);
                check(filter==(i ? GL_NEAREST : GL_LINEAR));
                check(state(GL_DRAW_BUFFER0+i)==GL_COLOR_ATTACHMENT0+GLuint(i));
            }
            glClearDepth(0.375);
            glClear(GL_DEPTH_BUFFER_BIT);
            api->BindFramebuffer(GL_FRAMEBUFFER,lit);
            GLfloat stored{};
            glReadPixels(w-1,6,1,1,GL_DEPTH_COMPONENT,GL_FLOAT,&stored);
            check(stored > 0.374999f && stored < 0.375001f);
            api->BindFramebuffer(GL_DRAW_FRAMEBUFFER,draw);
            api->BindFramebuffer(GL_READ_FRAMEBUFFER,read);
        }
        check(!glIsTexture(depth) && !api->IsFramebuffer(fbo) && !api->IsFramebuffer(lit));
        check(glGetError()==GL_NO_ERROR && !api->errors);
    }
    glClearDepth(oldClear);
    std::cout << "48 frame plans, 12 immutable target pairs and shared-depth reads passed\n";
}
}
