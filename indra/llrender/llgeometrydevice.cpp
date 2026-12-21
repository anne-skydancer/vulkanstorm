// SPDX-License-Identifier: GPL-3.0-or-later
#include "linden_common.h"
#include "llgeometrydevice.h"
#include "llgl.h"
#include "llglheaders.h"
#include "llglslshader.h"
#include "llrender.h"
#include "llrendertarget.h"
#include "llvertexbuffer.h"
#include "llmeshsupply.h"

#if LL_WINDOWS
#include "llgeometrygl.h"
#include <atomic>
#include <new>
#endif

namespace llgeometry
{
#if !LL_WINDOWS
void initialize() noexcept {}
void shutdown() noexcept {}
bool available() noexcept { return false; }
bool active() noexcept { return false; }
bool inGBuffer() noexcept { return false; }
bool canSubmitSun(const LLRenderTarget&) noexcept { return false; }
Display::Display(bool) noexcept {}
Display::~Display() = default;
GBuffer::GBuffer(LLRenderTarget&) noexcept {}
GBuffer::~GBuffer() = default;
bool submit(const Draw&, std::uint32_t) noexcept { return false; }
bool submitBatch(const Draw*, std::uint32_t, std::uint32_t) noexcept { return false; }
#else
namespace
{
using gl46::Word;
using gl46::Serial;

// Only the window thread installs a device. Shared upload contexts run
// LLRender::init(false) and LLRender::shutdown() without entering here.
struct Owner final
{
    explicit Owner(Serial epoch) : device(epoch, 512ull << 20) {}
    HGLRC context = wglGetCurrentContext();
    gl46::Device device;
    bool drawing{}, fault{};
    unsigned depth{};
    LLRenderTarget* target{};
    GLuint fbo{}, depthName{}, images[4]{};
    Word width{}, height{}, colors{};

    bool current() const noexcept { return context == wglGetCurrentContext(); }
    bool bound() const noexcept
    {
        return target && LLRenderTarget::getCurrentBoundTarget() == target &&
            LLRenderTarget::sCurFBO == fbo && LLRenderTarget::sCurResX == width &&
            LLRenderTarget::sCurResY == height && target->getDepth() == depthName &&
            target->getNumTextures() == colors;
    }

    // Validate the target submitted after the optional depth prepass.
    // Validate the actual routing on first use and after reallocation.
    bool enter(LLRenderTarget& rt) noexcept
    {
        const auto n = rt.getNumTextures();
        if (target || !rt.getDepth() || !LLRenderTarget::sCurFBO ||
            !rt.getWidth() || !rt.getHeight() || (n != 3 && n != 4))
            return false;
        bool changed = fbo != LLRenderTarget::sCurFBO || depthName != rt.getDepth() ||
            width != rt.getWidth() || height != rt.getHeight() || colors != n;
        target = &rt;
        fbo = LLRenderTarget::sCurFBO;
        depthName = rt.getDepth();
        width = rt.getWidth();
        height = rt.getHeight();
        colors = n;
        for (Word i = 0; i < n; ++i)
        {
            const auto image = rt.getTexture(i);
            changed |= images[i] != image;
            images[i] = image;
        }
        if (bound() && (!changed || verify())) return true;
        target = nullptr;
        fbo = 0;
        return false;
    }

    bool verify() const noexcept
    {
        GLint framebuffer{}, viewport[4]{};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
        glGetIntegerv(GL_VIEWPORT, viewport);
        if (GLuint(framebuffer) != fbo || viewport[0] || viewport[1] ||
            Word(viewport[2]) != width || Word(viewport[3]) != height) return false;
        auto attached = [](GLenum point, GLuint image)
        {
            GLint name{};
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, point,
                GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
            return image && GLuint(name) == image;
        };
        for (Word i = 0; i < colors; ++i)
        {
            GLint route{};
            glGetIntegerv(GL_DRAW_BUFFER0 + i, &route);
            if (GLuint(route) != GL_COLOR_ATTACHMENT0 + i ||
                !attached(GL_COLOR_ATTACHMENT0 + i, images[i])) return false;
        }
        return attached(GL_DEPTH_ATTACHMENT, depthName);
    }
};

// No implicit GL operations on thread exit. Explicit shutdown precedes
// the viewer's context destruction and is independent of upload workers.
thread_local Owner* owner = nullptr;

bool supported() noexcept
{
    if (!wglGetCurrentContext() || gGLManager.mGLVersion < 4.6f) return false;
    GLint profile{}, attributes{}, bindings{};
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
    glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &attributes);
    glGetIntegerv(GL_MAX_VERTEX_ATTRIB_BINDINGS, &bindings);
    return (profile & GL_CONTEXT_CORE_PROFILE_BIT) && attributes >= 14 && bindings >= 14 &&
        glCreateBuffers && glDeleteBuffers && glNamedBufferStorage && glNamedBufferSubData &&
        glGetNamedBufferParameteri64v && glMapNamedBufferRange && glBindBuffer &&
        glCreateVertexArrays && glDeleteVertexArrays && glBindVertexArray && glBindVertexBuffers &&
        glEnableVertexArrayAttrib && glVertexArrayAttribFormat && glVertexArrayAttribIFormat &&
        glVertexArrayAttribBinding && glVertexArrayVertexBuffers && glVertexArrayElementBuffer &&
        glGetFramebufferAttachmentParameteriv &&
        glMultiDrawElementsIndirect && glDrawRangeElementsBaseVertex && glDrawElementsBaseVertex &&
        glFenceSync && glClientWaitSync && glDeleteSync && glGetGraphicsResetStatus;
}

bool acquire(llmesh::Region& region, Word mask, Word stride, Word count, Word bytes) noexcept
{
    return owner && !owner->fault && owner->current() &&
        owner->device.acquire(region, mask, stride, count, bytes);
}

void release(const llmesh::Region& region) noexcept
{
    if (owner) owner->device.release(region);
}

Word allocate(Word bytes) noexcept
{
    return owner && !owner->fault && owner->current() ? gl46::Device::allocate(bytes) : 0;
}

llmesh::Receipt detach(Word name) noexcept
{
    if (!owner) return {};
    if (!owner->current()) return {owner->device.supply.epoch, UINT64_MAX};
    return owner->device.detach(name);
}
}

void initialize() noexcept
{
    if (owner || llmesh::active || !supported()) return;
    static std::atomic<Serial> epoch{1};
    auto* candidate = new (std::nothrow) Owner(epoch.fetch_add(1, std::memory_order_relaxed));
    if (!candidate || !candidate->device.open())
    {
        delete candidate;
        LL_WARNS("RenderInit") << "Geometry command storage unavailable, keeping viewer buffers" << LL_ENDL;
        return;
    }
    owner = candidate;
    auto& supply = owner->device.supply;
    supply.allocate = allocate;
    supply.detach = detach;
    supply.acquire = acquire;
    supply.release = release;
    llmesh::active = &supply;
    LL_INFOS("RenderInit") << "OpenGL 4.6 geometry device initialized" << LL_ENDL;
}

void shutdown() noexcept
{
    if (!owner) return;
    if (owner->current() && glGetGraphicsResetStatus() == GL_NO_ERROR)
    {
        llmesh::restoreBindings();
        owner->device.close();
    }
    else
    {
        // A reset or a different context invalidates the owner's VAOs.
        // Never issue a delete against recycled names in another context.
        llmesh::abandonBindings();
    }
    llmesh::active = nullptr;
    delete owner;
    owner = nullptr;
}

Display::Display(bool snapshot) noexcept
{
    if (!owner) return;
    mOwner = true;
    if (++owner->depth != 1 || snapshot || owner->fault || !owner->current()) return;
    if (glGetGraphicsResetStatus() != GL_NO_ERROR || !owner->device.begin())
    {
        owner->fault = true;
        LL_WARNS("Render") << "Geometry queue unavailable, suspending allocation and submission" << LL_ENDL;
        return;
    }
    owner->drawing = true;
}

Display::~Display()
{
    if (!mOwner || !owner || --owner->depth || !owner->drawing) return;
    owner->drawing = false;
    if (!owner->current() || !owner->device.end())
    {
        owner->fault = true;
        LL_WARNS("Render") << "Geometry fence unavailable, suspending range reuse" << LL_ENDL;
    }
}

bool available() noexcept
{
    return owner && !owner->fault && owner->current();
}

bool active() noexcept
{
    return owner && owner->drawing && owner->depth == 1;
}

GBuffer::GBuffer(LLRenderTarget& rt) noexcept
    : mOwner(active() && owner->enter(rt))
{
}

GBuffer::~GBuffer()
{
    if (mOwner && owner) owner->target = nullptr;
}

bool inGBuffer() noexcept
{
    return active() && owner->bound();
}

bool canSubmitSun(const LLRenderTarget& cascade) noexcept
{
    // The viewer owns the directional target and has already bound it.
    // Never submit into a nested view, another cascade or an upload context.
    return active() && !owner->target && owner->current() &&
        LLRenderTarget::getCurrentBoundTarget() == &cascade &&
        LLRenderTarget::sCurFBO && cascade.getDepth() &&
        LLRenderTarget::sCurResX == cascade.getWidth() &&
        LLRenderTarget::sCurResY == cascade.getHeight();
}

bool submit(const Draw& draw, Word mask) noexcept
{
    return submitBatch(&draw, 1, mask);
}

bool submitBatch(const Draw* draws, Word count, Word mask) noexcept
{
    if (!active() || !draws || !count || count > 64) return false;
    const auto* shader = LLGLSLShader::sCurBoundShaderPtr;
    if (!shader || !shader->mProgramObject || shader->mProgramObject != LLGLSLShader::sCurBoundShader ||
        (mask && mask != shader->mAttributeMask)) return false;
    mask = shader->mAttributeMask;

    gl46::Source first;
    gl46::Command commands[64];
    for (Word i = 0; i < count; ++i)
    {
        gl46::Source src;
        const auto& d = draws[i];
        if (!d.buffer || !gl46::describe(src, commands[i], *d.buffer, mask,
                owner->device.supply.epoch, d.start, d.end, d.count, d.offset)) return false;
        if (!i) first = src;
        else if (!first.page || !src.page || src.vertices != first.vertices ||
                 src.indices != first.indices || src.type != first.type ||
                 src.page->layout != first.page->layout) return false;
        llassert(d.buffer->validateRange(d.start, d.end, d.count, d.offset));
    }

    gGL.syncMatrices();
    return owner->device.issue(*draws[0].buffer, first, commands, count, LLVertexBuffer::boundVertexArray());
}
#endif
}
