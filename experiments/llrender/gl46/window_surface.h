// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"

namespace render::gl46
{
// One composition target for a double-buffered window. The host can nest
// temporary targets but must return to the acquired target before presenting.
// The device owns both images, including all generations pending retirement.
class WindowSurface final
{
    Device& device;
    PFNGLBLITNAMEDFRAMEBUFFERPROC blit;
    PFNGLENABLEIPROC enable;
    PFNGLDISABLEIPROC disable;
    Handle color{}, depth{};
    Receipt lastResize{};
    std::uint32_t width{}, height{};
    bool acquired{};

    void releaseImages()
    {
        if (!color.id) return;
        device.retire(color);
        device.retire(depth);
        color=depth={};
    }

    void resize(std::uint32_t w, std::uint32_t h)
    {
        // At most one obsolete generation can remain in flight. No wait
        // on steady displays. Keep the existing surface on allocation failure.
        if (lastResize.serial) device.wait(lastResize);
        auto next=device.image({w,h,Format::rgba8,true});
        Handle z{};
        try
        {
            z=device.image({w,h,Format::depth32f});
            auto& gl=device.gl;
            auto fbo=device.get(next,Device::Type::texture).fbo;
            gl.NamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,device.get(z,Device::Type::texture).name,0);
            if (gl.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
                throw std::runtime_error("incomplete presentation target");
            Device::check("window attachments");
        }
        catch (...)
        {
            device.retire(next);
            if (z.id) device.retire(z);
            throw;
        }
        if (color.id)
        {
            lastResize={device.identity(),device.get(color,Device::Type::texture).last};
            releaseImages();
        }
        width=w;
        height=h;
        color=next;
        depth=z;
    }

    Receipt finish(bool present)
    {
        using namespace sync;
        device.owner();
        if (!acquired) throw std::logic_error("window target not acquired");
        const auto submission=device.nextReceipt();
        auto& dst=device.get(color,Device::Type::texture);
        auto& z=device.get(depth,Device::Type::texture);
        GLint draw{}, read{};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read);
        if (GLuint(draw)!=dst.fbo || GLuint(read)!=dst.fbo)
            throw std::logic_error("unbalanced render targets at presentation");

        const auto serial=submission.serial;
        device.lower(device.planner.step(serial,{
            {Range::image(color.id),serial,Stage::colorOutput,sync::Access::colorWrite},
            {Range::image(depth.id),serial,Stage::depthTests,sync::Access::depthWrite}}));
        dst.last=dst.version=z.last=z.version=serial;
        if (present)
        {
            device.lower(device.planner.step(serial,{
                {Range::image(color.id),serial,Stage::transfer,sync::Access::transferRead}}));
            // The producer has already applied display transfer. Neither a
            // leftover UI clip nor the platform sRGB flag may modify the copy.
            const bool clip=glIsEnabled(GL_SCISSOR_TEST)!=0;
            const bool encode=glIsEnabled(GL_FRAMEBUFFER_SRGB)!=0;
            if (clip) disable(GL_SCISSOR_TEST,0);
            if (encode) glDisable(GL_FRAMEBUFFER_SRGB);
            blit(dst.fbo,0,0,0,width,height,0,0,width,height,GL_COLOR_BUFFER_BIT,GL_NEAREST);
            if (encode) glEnable(GL_FRAMEBUFFER_SRGB);
            if (clip) enable(GL_SCISSOR_TEST,0);
        }
        Device::check("window producer or presentation");
        device.timeline.submit();
        acquired=false;
        return submission;
    }

public:
    template<class Loader>
    WindowSurface(Device& d, PFNGLBLITNAMEDFRAMEBUFFERPROC copy, Loader lookup):device(d),blit(copy)
    {
        enable=reinterpret_cast<PFNGLENABLEIPROC>(lookup("glEnablei"));
        disable=reinterpret_cast<PFNGLDISABLEIPROC>(lookup("glDisablei"));
        if (!copy || !enable || !disable) throw std::invalid_argument("missing window operations");
    }
    WindowSurface(const WindowSurface&)=delete;
    WindowSurface& operator=(const WindowSurface&)=delete;

    // The returned name is private to the temporary LLRenderTarget bridge.
    // Re-acquisition closes a skipped swap (e.g. a tiled screenshot) without
    // publishing it to the window. Zero-area windows never allocate or swap.
    GLuint acquire(std::uint32_t w, std::uint32_t h)
    {
        device.poll();
        if (acquired) finish(false);
        if (!w || !h) return 0;
        if (!color.id || width!=w || height!=h) resize(w,h);
        auto fbo=device.get(color,Device::Type::texture).fbo;
        device.gl.BindFramebuffer(GL_FRAMEBUFFER,fbo);
        acquired=true;
        return fbo;
    }
    Receipt present() { return finish(true); }
    void close()
    {
        device.owner();
        if (acquired) finish(false);
        device.gl.BindFramebuffer(GL_FRAMEBUFFER,0);
        releaseImages();
    }
};
} // namespace render::gl46
