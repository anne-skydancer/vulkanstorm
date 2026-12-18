// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <initializer_list>

// Include after the GL 4.6 loader. The caller arms a main view by calling
// wholeBegin only on requested displays. A worker or an unarmed display
// executes the original draw once, with no GL state queries.
class LLDrawInfo;
namespace render_extract
{
bool wholeOwned(const LLDrawInfo& info);
inline bool wholeActive() noexcept;
inline bool wholeBegin(int w, int h, GLuint deferredDepth) noexcept;
inline void wholeEndOpaque() noexcept;
inline void wholeBeginAlpha() noexcept;
inline void wholeEndAlpha() noexcept;
inline void wholeRelease() noexcept;
template<class Draw> void wholeDraw(bool self, Draw draw);

// Available after wholeEndOpaque until the next wholeBegin or wholeRelease.
// Compare the two D24 texels exactly, rejecting a clear value of 1.
inline GLuint wholeOpaqueDepth() noexcept;
inline GLuint wholeSceneDepth() noexcept; // private snapshot of the finished G-buffer
// Available after wholeEndAlpha. Read .a of the RGBA16F texture.
// It contains the maximum surviving self alpha at or before opaque depth.
inline GLuint wholeAlphaCoverage() noexcept;
inline unsigned wholeOpaqueDraws() noexcept;
inline unsigned wholeAlphaDraws() noexcept;

namespace whole_detail
{
enum class Stage { idle, opaque, lighting, alpha, complete };
struct State
{
    Stage stage = Stage::idle;
    GLuint opaque = 0, scene = 0, coverage = 0;
    GLuint opaqueFbo = 0, alphaFbo = 0;
    GLuint source = 0; // borrowed name only, never attached or deleted
    int width = 0, height = 0;
    unsigned opaqueCount = 0, alphaCount = 0;
    bool inside = false;
};
inline thread_local State state;

inline bool matches(GLuint texture, int w, int h) noexcept
{
    if (!texture || !glIsTexture(texture)) return false;
    GLint width=0, height=0, format=0;
    glGetTextureLevelParameteriv(texture,0,GL_TEXTURE_WIDTH,&width);
    glGetTextureLevelParameteriv(texture,0,GL_TEXTURE_HEIGHT,&height);
    glGetTextureLevelParameteriv(texture,0,GL_TEXTURE_INTERNAL_FORMAT,&format);
    return width==w && height==h && format==GL_DEPTH_COMPONENT24;
}

inline void allocate(GLuint& texture, GLenum format, int width, int height) noexcept
{
    glCreateTextures(GL_TEXTURE_2D,1,&texture);
    glTextureStorage2D(texture,1,format,width,height);
    glTextureParameteri(texture,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTextureParameteri(texture,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTextureParameteri(texture,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTextureParameteri(texture,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
}
}

inline void wholeRelease() noexcept
{
    auto& s=whole_detail::state;
    if (s.opaqueFbo) glDeleteFramebuffers(1,&s.opaqueFbo);
    if (s.alphaFbo) glDeleteFramebuffers(1,&s.alphaFbo);
    if (s.opaque) glDeleteTextures(1,&s.opaque);
    if (s.scene) glDeleteTextures(1,&s.scene);
    if (s.coverage) glDeleteTextures(1,&s.coverage);
    s={};
}

inline bool wholeBegin(int w,int h,GLuint deferredDepth) noexcept
{
    using namespace whole_detail;
    auto& s=state;
    s.stage=Stage::idle;
    s.opaqueCount=s.alphaCount=0;
    if (w<1 || h<1 || w>8192 || h>8192 ||
        !matches(deferredDepth,w,h) || deferredDepth==s.opaque || deferredDepth==s.scene)
        return false;
    if (s.width!=w || s.height!=h)
    {
        wholeRelease();
        allocate(s.opaque,GL_DEPTH_COMPONENT24,w,h);
        allocate(s.scene,GL_DEPTH_COMPONENT24,w,h);
        allocate(s.coverage,GL_RGBA16F,w,h);
        glCreateFramebuffers(1,&s.opaqueFbo);
        glNamedFramebufferTexture(s.opaqueFbo,GL_DEPTH_ATTACHMENT,s.opaque,0);
        glNamedFramebufferDrawBuffer(s.opaqueFbo,GL_NONE);
        glNamedFramebufferReadBuffer(s.opaqueFbo,GL_NONE);
        glCreateFramebuffers(1,&s.alphaFbo);
        glNamedFramebufferTexture(s.alphaFbo,GL_DEPTH_ATTACHMENT,s.scene,0);
        glNamedFramebufferTexture(s.alphaFbo,GL_COLOR_ATTACHMENT0,s.coverage,0);
        glNamedFramebufferDrawBuffer(s.alphaFbo,GL_COLOR_ATTACHMENT0);
        glNamedFramebufferReadBuffer(s.alphaFbo,GL_NONE);
        if (glCheckNamedFramebufferStatus(s.opaqueFbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE ||
            glCheckNamedFramebufferStatus(s.alphaFbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
        {
            wholeRelease();
            return false;
        }
        s.width=w;
        s.height=h;
    }
    const GLfloat farDepth=1.f;
    glClearTexImage(s.opaque,0,GL_DEPTH_COMPONENT,GL_FLOAT,&farDepth);
    s.source=deferredDepth;
    s.stage=Stage::opaque;
    return true;
}

inline void wholeEndOpaque() noexcept
{
    using namespace whole_detail;
    auto& s=state;
    if (s.stage!=Stage::opaque) return;
    s.stage=Stage::idle;
    if (!matches(s.source,s.width,s.height)) return;
    // Take the occlusion reference before forward passes can modify depth.
    glCopyImageSubData(s.source,GL_TEXTURE_2D,0,0,0,0,s.scene,GL_TEXTURE_2D,0,0,0,0,
                       s.width,s.height,1);
    s.source=0;
    s.stage=Stage::lighting;
}

inline void wholeBeginAlpha() noexcept
{
    using namespace whole_detail;
    auto& s=state;
    if (s.stage!=Stage::lighting) return;
    glClearTexImage(s.coverage,0,GL_RGBA,GL_FLOAT,nullptr);
    s.stage=Stage::alpha;
}

inline void wholeEndAlpha() noexcept
{
    using namespace whole_detail;
    if (state.stage==Stage::alpha) state.stage=Stage::complete;
}

inline bool wholeActive() noexcept
{
    using namespace whole_detail;
    return !state.inside && (state.stage==Stage::opaque || state.stage==Stage::alpha);
}

inline GLuint wholeOpaqueDepth() noexcept
{
    using namespace whole_detail;
    return state.stage>=Stage::lighting ? state.opaque : 0;
}

inline GLuint wholeSceneDepth() noexcept
{
    using namespace whole_detail;
    return state.stage>=Stage::lighting ? state.scene : 0;
}

inline GLuint wholeAlphaCoverage() noexcept
{
    using namespace whole_detail;
    return state.stage==Stage::complete ? state.coverage : 0;
}

inline unsigned wholeOpaqueDraws() noexcept { return whole_detail::state.opaqueCount; }
inline unsigned wholeAlphaDraws() noexcept { return whole_detail::state.alphaCount; }

namespace whole_detail
{
// The callback is a geometry draw with ordinary framebuffer outputs.
// Never repeat an occlusion measurement or a transform feedback draw.
inline bool compatible(const State& s, GLint target) noexcept
{
    if (!target || glIsEnabled(GL_RASTERIZER_DISCARD)) return false;
    GLint view[4]{};
    glGetIntegerv(GL_VIEWPORT,view);
    if (view[0] || view[1] || view[2]!=s.width || view[3]!=s.height) return false;
    if (s.stage==Stage::opaque)
    {
        GLint kind=0, depth=0;
        glGetNamedFramebufferAttachmentParameteriv(target,GL_DEPTH_ATTACHMENT,
                                                    GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE,&kind);
        if (kind!=GL_TEXTURE) return false;
        glGetNamedFramebufferAttachmentParameteriv(target,GL_DEPTH_ATTACHMENT,
                                                    GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,&depth);
        if (GLuint(depth)!=s.source) return false;
    }
    else
    {
        // The glow redraws share the same batch paths as real surfaces
        // but write emissive strength to destination alpha only.
        GLboolean colour[4]{};
        glGetBooleani_v(GL_COLOR_WRITEMASK,0,colour);
        if (!colour[0] && !colour[1] && !colour[2]) return false;
    }
    GLboolean feedback=GL_FALSE;
    glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE,&feedback);
    if (feedback) return false;
    for (GLenum key : {GL_SAMPLES_PASSED,GL_ANY_SAMPLES_PASSED,GL_ANY_SAMPLES_PASSED_CONSERVATIVE})
    {
        GLint query=0;
        glGetQueryiv(key,GL_CURRENT_QUERY,&query);
        if (query) return false;
    }
    return true;
}

struct Restore
{
    GLint target, depthFunc=0, rgb=0, alpha=0;
    GLboolean depthTest, depthWrite=GL_FALSE, blend=GL_FALSE, mask[4]{};
    bool forward;

    Restore(GLint original,const State& s)
        : target(original), depthTest(glIsEnabled(GL_DEPTH_TEST)), forward(s.stage==Stage::alpha)
    {
        glGetIntegerv(GL_DEPTH_FUNC,&depthFunc);
        glGetBooleanv(GL_DEPTH_WRITEMASK,&depthWrite);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,forward ? s.alphaFbo : s.opaqueFbo);
        if (!depthTest) glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(forward ? GL_FALSE : GL_TRUE);
        if (forward)
        {
            // Every layer tests against the same immutable opaque snapshot.
            // Zero-alpha fragments never hide a deeper nonzero layer. This
            // measures potential coverage, not final transmittance or an
            // MSAA resolve. Other avatars' blended layers are not occluders.
            blend=glIsEnabledi(GL_BLEND,0);
            glGetBooleani_v(GL_COLOR_WRITEMASK,0,mask);
            glGetIntegeri_v(GL_BLEND_EQUATION_RGB,0,&rgb);
            glGetIntegeri_v(GL_BLEND_EQUATION_ALPHA,0,&alpha);
            glColorMaski(0,GL_FALSE,GL_FALSE,GL_FALSE,GL_TRUE);
            if (!blend) glEnablei(GL_BLEND,0);
            glBlendEquationSeparatei(0,GL_MAX,GL_MAX);
        }
    }

    ~Restore()
    {
        if (forward)
        {
            glBlendEquationSeparatei(0,rgb,alpha);
            if (!blend) glDisablei(GL_BLEND,0);
            glColorMaski(0,mask[0],mask[1],mask[2],mask[3]);
        }
        glDepthMask(depthWrite);
        glDepthFunc(depthFunc);
        if (!depthTest) glDisable(GL_DEPTH_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,target);
    }
};
}

template<class Draw>
void wholeDraw(bool self, Draw draw)
{
    using namespace whole_detail;
    if (!self || !wholeActive())
    {
        draw();
        return;
    }
    struct Guard
    {
        Guard() { state.inside=true; }
        ~Guard() { state.inside=false; }
    } guard;
    draw();
    GLint target=0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&target);
    if (!compatible(state,target)) return;
    Restore restore(target,state);
    draw();
    if (restore.forward) ++state.alphaCount;
    else ++state.opaqueCount;
}
} // namespace render_extract
