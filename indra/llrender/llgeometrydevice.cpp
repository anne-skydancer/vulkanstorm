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

#if LL_HAS_GL46_DEVICE
#include "llgl46entry.h"
#include "llgeometrygl.h"
#include "llmeshgl46.h"
#include "llpalettebuffer.h"
#include "llwindowgl.h"
#include <atomic>
#include <new>
#endif

namespace llgeometry
{
#if !LL_HAS_GL46_DEVICE
void initialize() noexcept {}
void shutdown() noexcept {}
bool available() noexcept { return false; }
bool acquireWindow(std::uint32_t, std::uint32_t) noexcept { return true; }
bool prepareSwap() noexcept { return true; }
bool active() noexcept { return false; }
bool inGBuffer() noexcept { return false; }
bool canSubmitSun(const LLRenderTarget&) noexcept { return false; }
Palette uploadPalette(const void*, const float*, std::uint32_t) noexcept { return {}; }
Display::Display(bool) noexcept {}
Display::~Display() = default;
GBuffer::GBuffer(LLRenderTarget&) noexcept {}
GBuffer::~GBuffer() = default;
bool submit(const Draw&, std::uint32_t) noexcept { return false; }
bool submitBatch(const Draw*, std::uint32_t, std::uint32_t) noexcept { return false; }
#else
bool supportsDisplayPalette() noexcept
{
    if (gGLManager.mGLVersion < 4.6f) return false;
#if LL_WINDOWS
    if (!wglGetCurrentContext()) return false;
#else
    if (!SDL_GL_GetCurrentContext()) return false;
#endif
    GLint major{}, minor{};
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (major < 4 || (major == 4 && minor < 6)) return false;
    // Missing palette features only disable this optional range. Keep
    // geometry submission and the ordinary uniform path independent.
    if (!LL_GL46_ENTRY(glBindBuffersBase) || !LL_GL46_ENTRY(glBindBuffersRange) ||
        !LL_GL46_ENTRY(glGetIntegeri_v) || !LL_GL46_ENTRY(glGetInteger64i_v) ||
        !LL_GL46_ENTRY(glProgramUniform1i)) return false;
    GLint profile{}, bindings{}, blocks{};
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
    glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &bindings);
    glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &blocks);
    return profile == GL_CONTEXT_CORE_PROFILE_BIT && bindings > GLint(pose::binding) && blocks > 0;
}

bool supportsMeshStore() noexcept
{
    if (!supportsDisplayPalette()) return false;
    if (!LL_GL46_ENTRY(glCopyNamedBufferSubData) ||
        !LL_GL46_ENTRY(glVertexArrayBindingDivisor) ||
        !LL_GL46_ENTRY(glVertexArrayVertexBuffer) ||
        !LL_GL46_ENTRY(glDrawElementsInstancedBaseVertexBaseInstance) ||
        !LL_GL46_ENTRY(glBindBufferRange) ||
        !LL_GL46_ENTRY(glFlushMappedNamedBufferRange) ||
        !LL_GL46_ENTRY(glGetProgramInterfaceiv) ||
        !LL_GL46_ENTRY(glGetProgramResourceiv) ||
        !LL_GL46_ENTRY(glGetInteger64v))
    {
        return false;
    }
    GLint vertexBlocks{}, combinedBlocks{}, uboBindings{};
    glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &vertexBlocks);
    glGetIntegerv(GL_MAX_COMBINED_SHADER_STORAGE_BLOCKS, &combinedBlocks);
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS, &uboBindings);
    return vertexBlocks >= 3 && combinedBlocks >= 4 && uboBindings > 8;
}

namespace
{
using gl46::Word;
using gl46::Serial;

// Only the window thread installs a device. Shared upload contexts run
// LLRender::init(false) and LLRender::shutdown() without entering here.
struct Owner final
{
    explicit Owner(Serial epoch) : device(epoch, 512ull << 20), meshStore(epoch) {}
#if LL_WINDOWS
    HGLRC context = wglGetCurrentContext();
    HDC drawable = wglGetCurrentDC();
    bool current() const noexcept { return context == wglGetCurrentContext() && drawable == wglGetCurrentDC(); }
#else
    SDL_GLContext context = SDL_GL_GetCurrentContext();
    SDL_Window* drawable = SDL_GL_GetCurrentWindow();
    bool current() const noexcept { return context == SDL_GL_GetCurrentContext() && drawable == SDL_GL_GetCurrentWindow(); }
#endif
    const bool paletteSupported = supportsDisplayPalette();
    const bool meshStoreSupported = supportsMeshStore();
    gl46::PaletteBuffer palettes;
    gl46::Device device;
    gl46::GlMeshRuntime meshStore;
    bool meshStoreReady{};
    gl46::WindowSurface surface;
    bool drawing{}, fault{};
    unsigned depth{};
    LLRenderTarget* target{};
    GLuint fbo{}, depthName{}, images[4]{};
    Word width{}, height{}, colors{};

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
    if (gGLManager.mGLVersion < 4.6f) return false;
#if LL_WINDOWS
    if (!wglGetCurrentContext() || !wglGetCurrentDC() || !WindowFromDC(wglGetCurrentDC())) return false;
#else
    if (!SDL_GL_GetCurrentContext() || !SDL_GL_GetCurrentWindow()) return false;
#endif
    // Admission is on the final drawable, not the bootstrap or a nested
    // target. A compatibility or multisampled window keeps the viewer path.
    GLint major{}, minor{}, draw{}, read{}, back{}, samples{-1};
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (major < 4 || (major == 4 && minor < 6)) return false;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    if (draw || read) return false;
    glGetIntegerv(GL_DOUBLEBUFFER, &back);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &samples);
    if (back != GL_TRUE || samples != 0) return false;
    GLint profile{}, attributes{}, bindings{};
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
    glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &attributes);
    glGetIntegerv(GL_MAX_VERTEX_ATTRIB_BINDINGS, &bindings);
    return profile == GL_CONTEXT_CORE_PROFILE_BIT && attributes >= 14 && bindings >= 14 &&
        LL_GL46_ENTRY(glCreateBuffers) && LL_GL46_ENTRY(glDeleteBuffers) &&
        LL_GL46_ENTRY(glNamedBufferStorage) && LL_GL46_ENTRY(glNamedBufferSubData) &&
        LL_GL46_ENTRY(glGetNamedBufferParameteri64v) && LL_GL46_ENTRY(glMapNamedBufferRange) &&
        LL_GL46_ENTRY(glBindBuffer) && LL_GL46_ENTRY(glCreateVertexArrays) &&
        LL_GL46_ENTRY(glDeleteVertexArrays) && LL_GL46_ENTRY(glBindVertexArray) &&
        LL_GL46_ENTRY(glBindVertexBuffers) && LL_GL46_ENTRY(glEnableVertexArrayAttrib) &&
        LL_GL46_ENTRY(glVertexArrayAttribFormat) && LL_GL46_ENTRY(glVertexArrayAttribIFormat) &&
        LL_GL46_ENTRY(glVertexArrayAttribBinding) && LL_GL46_ENTRY(glVertexArrayVertexBuffers) &&
        LL_GL46_ENTRY(glVertexArrayElementBuffer) && LL_GL46_ENTRY(glGetFramebufferAttachmentParameteriv) &&
        LL_GL46_ENTRY(glMultiDrawElementsIndirect) && LL_GL46_ENTRY(glDrawRangeElementsBaseVertex) &&
        LL_GL46_ENTRY(glDrawElementsBaseVertex) && LL_GL46_ENTRY(glFenceSync) &&
        LL_GL46_ENTRY(glClientWaitSync) && LL_GL46_ENTRY(glDeleteSync) &&
        LL_GL46_ENTRY(glGetGraphicsResetStatus) && glGetGraphicsResetStatus() == GL_NO_ERROR;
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
    owner->surface.open();
    if (owner->meshStoreSupported)
    {
        owner->meshStoreReady = owner->meshStore.open();
    }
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
        owner->palettes.restore();
        owner->meshStore.close();
        owner->meshStoreReady = false;
        if (llrender::windowFramebuffer) glBindFramebuffer(GL_FRAMEBUFFER, 0);
        owner->surface.close();
        llmesh::restoreBindings();
        owner->device.close();
    }
    else
    {
        // A reset or a different context invalidates the owner's VAOs.
        // Never issue a delete against recycled names in another context.
        owner->meshStore.abandon();
        owner->meshStoreReady = false;
        llmesh::abandonBindings();
    }
    if (llrender::windowFramebuffer == LLRenderTarget::sCurFBO) LLRenderTarget::sCurFBO = 0;
    llrender::windowFramebuffer = 0;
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
    if (owner->meshStoreReady)
    {
        owner->meshStore.beginDisplay(owner->device.completedFence());
    }
    owner->drawing = true;
}

Display::~Display()
{
    if (!mOwner || !owner || --owner->depth || !owner->drawing) return;
    owner->drawing = false;
    const bool current = owner->current();
    if (current)
    {
        if (owner->meshStoreReady)
        {
            owner->meshStore.sealDisplay(owner->device.nextFence());
        }
        owner->palettes.restore();
    }
    if (!current || !owner->device.end())
    {
        owner->fault = true;
        LL_WARNS("Render") << "Geometry fence unavailable, suspending range reuse" << LL_ENDL;
    }
}

bool available() noexcept
{
    return owner && !owner->fault && owner->current();
}

bool acquireWindow(Word width, Word height) noexcept
{
    if (!owner) return true;
    if (!width || !height || !owner->current() || LLRenderTarget::getCurrentBoundTarget() ||
        LLRenderTarget::sCurFBO != llrender::windowFramebuffer) return false;
    const auto name = owner->fault ? 0u : owner->surface.acquire(width, height);
    if (name || llrender::windowFramebuffer) glBindFramebuffer(GL_FRAMEBUFFER, name);
    LLRenderTarget::sCurFBO = llrender::windowFramebuffer = name;
    return true;
}

bool prepareSwap() noexcept
{
    if (!llrender::windowFramebuffer) return true;
    return owner && owner->current() && !LLRenderTarget::getCurrentBoundTarget() &&
        LLRenderTarget::sCurFBO == llrender::windowFramebuffer &&
        owner->surface.present(llrender::windowFramebuffer);
}

bool active() noexcept
{
    return owner && owner->drawing && owner->depth == 1;
}

gl46::GlMeshRuntime* meshRuntime() noexcept
{
    return (owner && !owner->fault && owner->meshStoreReady && owner->current()) ? &owner->meshStore : nullptr;
}

gl46::Indirect* indirectQueue() noexcept
{
    return (owner && !owner->fault && owner->current()) ? &owner->device.indirectQueue() : nullptr;
}

std::uint64_t nextFenceSerial() noexcept
{
    return owner ? owner->device.nextFence() : 0;
}

std::uint64_t completedFenceSerial() noexcept
{
    return owner ? owner->device.completedFence() : 0;
}

Palette uploadPalette(const void* identity, const float* packed, Word joints) noexcept
{
    if (!active() || !available() || !owner->paletteSupported) return {};
    const auto pose = owner->device.uploadPalette(identity, packed, joints);
    owner->palettes.bind(pose.buffer);
    return pose;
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
    if (!active() || !draws || !count || count > 64 || !owner->current()) return false;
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
