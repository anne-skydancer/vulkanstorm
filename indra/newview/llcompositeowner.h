// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llrendertarget.h"
#include <cstdlib>
#include <optional>

extern U32 gFrameCount;

// Main deferred target only. Call allocate(target,enabled) immediately after
// LLRenderTarget::allocate, before sharing depth. Enclose renderGeomDeferred
// in begin(target) / end(), with a Pause around depth-read-only occlusion
// queries. Call release() on the display thread before releasing the target.
// texture() is a usampler2D. A texelFetch(...,0).r of 1 identifies an opaque
// static-volume winner. The receiver still needs a geometric floor test.
namespace llcompositeowner
{
namespace detail
{
struct Face
{
    GLint func{}, ref{}, mask{}, write{}, fail{}, zfail{}, pass{};

    void save(bool back)
    {
        glGetIntegerv(back ? GL_STENCIL_BACK_FUNC : GL_STENCIL_FUNC,&func);
        glGetIntegerv(back ? GL_STENCIL_BACK_REF : GL_STENCIL_REF,&ref);
        glGetIntegerv(back ? GL_STENCIL_BACK_VALUE_MASK : GL_STENCIL_VALUE_MASK,&mask);
        glGetIntegerv(back ? GL_STENCIL_BACK_WRITEMASK : GL_STENCIL_WRITEMASK,&write);
        glGetIntegerv(back ? GL_STENCIL_BACK_FAIL : GL_STENCIL_FAIL,&fail);
        glGetIntegerv(back ? GL_STENCIL_BACK_PASS_DEPTH_FAIL : GL_STENCIL_PASS_DEPTH_FAIL,&zfail);
        glGetIntegerv(back ? GL_STENCIL_BACK_PASS_DEPTH_PASS : GL_STENCIL_PASS_DEPTH_PASS,&pass);
    }

    void restore(GLenum face) const
    {
        glStencilFuncSeparate(face,func,ref,mask);
        glStencilMaskSeparate(face,write);
        glStencilOpSeparate(face,fail,zfail,pass);
    }
};

struct State
{
    const LLRenderTarget* target{};
    GLuint source{}, copy{}, fbo{};
    GLsizei width{}, height{};
    U32 frame{};
    bool ready{};
    Face front, back;
    std::optional<LLGLEnable> stencil;
};
inline thread_local State state;

inline bool recording()
{
#if LL_WINDOWS
    size_t length=0;
    return _wgetenv_s(&length,nullptr,0,L"VKSTORM_WHOLE") != 0 || length != 0;
#else
    return std::getenv("VKSTORM_WHOLE") != nullptr;
#endif
}

inline bool matches(GLuint name, GLint format, const State& s)
{
    GLint w=0, h=0, internal=0;
    glGetTextureLevelParameteriv(name,0,GL_TEXTURE_WIDTH,&w);
    glGetTextureLevelParameteriv(name,0,GL_TEXTURE_HEIGHT,&h);
    glGetTextureLevelParameteriv(name,0,GL_TEXTURE_INTERNAL_FORMAT,&internal);
    return internal==format && w==s.width && h==s.height;
}
}

inline bool active()
{
    const auto& s=detail::state;
    return s.fbo && s.fbo==LLRenderTarget::sCurFBO;
}

// Default to zero for every draw outside a positive claim. This includes
// avatar body draws, unrecognised rigid attachments and other draw pools.
// Only depth-passing, non-discarded fragments replace the previous owner.
struct Claim
{
    const bool mark;
    explicit Claim(bool eligible) : mark(eligible && active())
    {
        if (mark) glStencilFunc(GL_ALWAYS,1,0xff);
    }
    ~Claim() { if (mark) glStencilFunc(GL_ALWAYS,0,0xff); }
    Claim(const Claim&)=delete;
    Claim& operator=(const Claim&)=delete;
};

struct Pause
{
    LLGLDisable disable{active() ? GL_STENCIL_TEST : 0u};
};

inline void end()
{
    auto& s=detail::state;
    if (!s.fbo) return;
    gGL.flush();
    s.stencil.reset();
    s.front.restore(GL_FRONT);
    s.back.restore(GL_BACK);
    glNamedFramebufferTexture(s.fbo,GL_STENCIL_ATTACHMENT,0,0);
    const bool valid=active() && LLRenderTarget::getCurrentBoundTarget()==s.target &&
        s.frame==gFrameCount;
    s.fbo=0;
    if (!valid) return;
    // Sample the detached copy during lighting. The original shared depth
    // stays in GL_DEPTH_COMPONENT mode for all existing consumers.
    glCopyImageSubData(s.source,GL_TEXTURE_2D,0,0,0,0,
                       s.copy,GL_TEXTURE_2D,0,0,0,0,s.width,s.height,1);
    s.ready=true;
}

inline GLuint texture()
{
    const auto& s=detail::state;
    return s.ready && s.frame==gFrameCount ? s.copy : 0;
}

inline void release()
{
    auto& s=detail::state;
    if (s.fbo) end();
    if (s.copy) glDeleteTextures(1,&s.copy);
    s.target=nullptr;
    s.source=s.copy=0;
    s.ready=false;
}

inline bool allocate(LLRenderTarget& target, bool enabled)
{
    // LLRenderTarget::allocate can return the very same mutable image.
    // Reuse the matching allocation, including after a same-size request.
    auto& s=detail::state;
    if (enabled && !detail::recording() && s.target==&target && s.source &&
        s.source==target.getDepth() && s.copy && detail::matches(s.source,GL_DEPTH24_STENCIL8,s))
    {
        s.ready=false;
        return true;
    }
    release();
    if (!enabled || gGLManager.mGLVersion<4.6f || detail::recording() ||
        !target.getDepth() || target.getUsage()!=LLTexUnit::TT_TEXTURE ||
        !target.getWidth() || !target.getHeight()) return false;
    s.width=static_cast<GLsizei>(target.getWidth());
    s.height=static_cast<GLsizei>(target.getHeight());
    const GLuint source=target.getDepth();
    GLint immutable=0;
    glGetTextureParameteriv(source,GL_TEXTURE_IMMUTABLE_FORMAT,&immutable);
    if (immutable || !detail::matches(source,GL_DEPTH_COMPONENT24,s)) return false;

    glCreateTextures(GL_TEXTURE_2D,1,&s.copy);
    if (!s.copy) return false;
    glTextureStorage2D(s.copy,1,GL_DEPTH24_STENCIL8,s.width,s.height);
    if (!detail::matches(s.copy,GL_DEPTH24_STENCIL8,s))
    {
        release();
        return false;
    }
    glTextureParameteri(s.copy,GL_DEPTH_STENCIL_TEXTURE_MODE,GL_STENCIL_INDEX);
    glTextureParameteri(s.copy,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTextureParameteri(s.copy,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTextureParameteri(s.copy,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTextureParameteri(s.copy,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);

    // Keep LLRenderTarget's existing mutable texture name and D24 precision.
    // No contents exist yet. Restore the exact GL bindings before any viewer
    // texture-unit calls so the LLTexUnit cache never observes this change.
    GLint old=0, unpack=0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D,&old);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&unpack);
    if (unpack) glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
    glBindTexture(GL_TEXTURE_2D,source);
    glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH24_STENCIL8,s.width,s.height,0,
                 GL_DEPTH_STENCIL,GL_UNSIGNED_INT_24_8,nullptr);
    glBindTexture(GL_TEXTURE_2D,old);
    if (unpack) glBindBuffer(GL_PIXEL_UNPACK_BUFFER,unpack);
    if (!detail::matches(source,GL_DEPTH24_STENCIL8,s))
    {
        release();
        return false;
    }
    s.source=source;
    s.target=&target;
    return true;
}

inline bool begin(LLRenderTarget& target)
{
    auto& s=detail::state;
    s.ready=false;
    if (s.fbo || s.target!=&target || !s.copy || s.source!=target.getDepth() ||
        LLRenderTarget::getCurrentBoundTarget()!=&target ||
        !detail::matches(s.source,GL_DEPTH24_STENCIL8,s)) return false;
    const GLuint fbo=LLRenderTarget::sCurFBO;
    if (!fbo || glIsEnabled(GL_STENCIL_TEST)) return false;
    GLint prev=0, depth=0;
    glGetNamedFramebufferAttachmentParameteriv(fbo,GL_STENCIL_ATTACHMENT,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE,&prev);
    glGetNamedFramebufferAttachmentParameteriv(fbo,GL_DEPTH_ATTACHMENT,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,&depth);
    if (prev!=GL_NONE || static_cast<GLuint>(depth)!=s.source) return false;

    gGL.flush();
    glNamedFramebufferTexture(fbo,GL_STENCIL_ATTACHMENT,s.source,0);
    if (glCheckNamedFramebufferStatus(fbo,GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
    {
        glNamedFramebufferTexture(fbo,GL_STENCIL_ATTACHMENT,0,0);
        return false;
    }
    s.front.save(false);
    s.back.save(true);
    s.stencil.emplace(GL_STENCIL_TEST);
    glStencilMask(0xff);
    glStencilFunc(GL_ALWAYS,0,0xff);
    glStencilOp(GL_KEEP,GL_KEEP,GL_REPLACE);
    {
        LLGLDisable scissor(GL_SCISSOR_TEST);
        const GLint zero=0;
        glClearNamedFramebufferiv(fbo,GL_STENCIL,0,&zero);
    }
    s.frame=gFrameCount;
    s.fbo=fbo;
    return true;
}
}
