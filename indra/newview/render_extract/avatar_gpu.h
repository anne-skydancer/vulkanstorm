// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

// The including translation unit supplies GL 4.6 (viewer loader or hidden WGL fixture).
namespace render_extract
{
// Private targets. No writes to the viewer's colour, shadow or depth textures.
// Keep copies in RGBA16F until every patch for a display has been captured.
// A single small conversion feeds a ring of pixel pack buffers.
struct AvatarGpu
{
    static constexpr int lamps = 10, patches = 4, side = 5, variants = 3;
    static constexpr int pre = lamps * variants, post = pre + 1;
    static constexpr int rows = side * patches * (post + 1), slots = 4;
    struct Point { int x, y; };
    using Points = std::array<Point, patches>;
    using Patch = std::array<float, side * side * 4>;
    using Read = std::array<Patch, patches>;
    std::array<Read, post + 1> pixels{};
    GLuint atlas = 0, shadow = 0, hdr = 0, screen = 0, strip = 0;
    std::array<GLuint, slots> pack{};
    std::array<GLsync, slots> done{};
    int width = 0, height = 0, size = 0;
    Points points{};
    GLint x0 = 0, y0 = 0, dx = 0, dy = 0;

    // Explicit, on the context that allocated the main projector atlases.
    void release()
    {
        if (shadow) glDeleteFramebuffers(1, &shadow);
        if (screen) glDeleteFramebuffers(1, &screen);
        if (atlas) glDeleteTextures(1, &atlas);
        if (hdr) glDeleteTextures(1, &hdr);
        if (strip) glDeleteTextures(1, &strip);
        for (auto& sync : done)
        {
            if (sync) glDeleteSync(sync);
            sync = nullptr;
        }
        if (pack[0]) glDeleteBuffers(slots, pack.data());
        pack.fill(0);
        shadow = screen = atlas = hdr = strip = 0;
        width = height = size = 0;
    }

    bool allocate(int n, bool sparse = false)
    {
        if (n == size && atlas) return true;
        if (n < 1 || n > (sparse ? 32768 : 8192)) return false;
        release();
        glCreateTextures(GL_TEXTURE_2D, 1, &atlas);
        if (sparse)
        {
            constexpr GLenum sparseTexture = 0x91A6; // GL_TEXTURE_SPARSE_ARB
            glTextureParameteri(atlas,sparseTexture,GL_TRUE);
            GLint enabled = 0;
            glGetTextureParameteriv(atlas,sparseTexture,&enabled);
            if (!enabled) { release(); return false; }
        }
        glTextureStorage2D(atlas, 1, GL_DEPTH_COMPONENT32F, n, n);
        glTextureParameteri(atlas, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTextureParameteri(atlas, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTextureParameteri(atlas, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTextureParameteri(atlas, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glCreateFramebuffers(1, &shadow);
        glNamedFramebufferTexture(shadow, GL_DEPTH_ATTACHMENT, atlas, 0);
        glNamedFramebufferDrawBuffer(shadow, GL_NONE);
        glNamedFramebufferReadBuffer(shadow, GL_NONE);
        if (glCheckNamedFramebufferStatus(shadow, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            release();
            return false;
        }
        glCreateTextures(GL_TEXTURE_2D, 1, &strip);
        glTextureStorage2D(strip, 1, GL_RGBA16F, side, rows);
        glCreateBuffers(slots, pack.data());
        for (auto buffer : pack)
            glNamedBufferStorage(buffer, sizeof(pixels), nullptr, GL_MAP_READ_BIT);
        size = n;
        return true;
    }

    bool prepare(int w, int h, const Points& samples)
    {
        if (!atlas || w < side || h < side || w > 8192 || h > 8192) return false;
        GLint v[4]{};
        glGetIntegerv(GL_VIEWPORT, v);
        if (v[0] || v[1] || v[2] != w || v[3] != h || glIsEnabled(GL_SCISSOR_TEST)) return false;
        // Reject non-default packing instead of changing the caller's row layout.
        for (GLenum key : {GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS,
                           GL_PACK_SWAP_BYTES, GL_PACK_IMAGE_HEIGHT, GL_PACK_SKIP_IMAGES})
        {
            GLint value = 0;
            glGetIntegerv(key, &value);
            if (value) return false;
        }
        points = samples;
        x0 = w;
        y0 = h;
        int x1 = 0, y1 = 0;
        for (auto p : points)
        {
            x0 = std::min(x0, p.x - side/2);
            y0 = std::min(y0, p.y - side/2);
            x1 = std::max(x1, p.x + side/2 + 1);
            y1 = std::max(y1, p.y + side/2 + 1);
        }
        if (x0 < 0 || y0 < 0 || x1 > w || y1 > h) return false;
        dx = x1 - x0;
        dy = y1 - y0;
        if (width != w || height != h)
        {
            if (hdr) glDeleteTextures(1, &hdr);
            if (!screen) glCreateFramebuffers(1, &screen);
            glCreateTextures(GL_TEXTURE_2D, 1, &hdr);
            glTextureStorage2D(hdr, 1, GL_RGBA16F, w, h);
            glNamedFramebufferTexture(screen, GL_COLOR_ATTACHMENT0, hdr, 0);
            width = w;
            height = h;
        }
        return glCheckNamedFramebufferStatus(screen, GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }

    void queue(GLuint texture, int index) const
    {
        // Both the main screen and the replay framebuffer use RGBA16F.
        // glCopyImageSubData preserves texel bits and the order of the four sites.
        for (int k = 0; k < patches; ++k)
        {
            glCopyImageSubData(texture, GL_TEXTURE_2D, 0, points[k].x - side/2, points[k].y - side/2, 0,
                               strip, GL_TEXTURE_2D, 0, 0, (index*patches+k)*side, 0, side, side, 1);
        }
    }

    // Replay the *same* draw with the same G-buffer, camera, filter, lamp, cookies,
    // transmittance and shader uniforms. Only the opaque shadow depth binding varies.
    template<class Draw>
    bool compare(int index, int unit, GLuint live, GLuint fixed, Draw draw) const
    {
        if (index < 0 || index >= lamps || unit < 0 || !live || !fixed || !screen) return false;
        GLint bound = 0, target = 0, box[4]{};
        glGetIntegeri_v(GL_TEXTURE_BINDING_2D, unit, &bound);
        if (GLuint(bound) != live || glIsEnabled(GL_SCISSOR_TEST)) return false;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
        glGetIntegerv(GL_SCISSOR_BOX, box);
        if (glIsEnabled(GL_DEPTH_TEST))
        {
            // Light volumes test scene depth. Never attach a writable viewer buffer.
            GLint kind = 0, depth = 0, writable = 0;
            glGetIntegerv(GL_DEPTH_WRITEMASK, &writable);
            if (!target || writable) return false;
            glGetNamedFramebufferAttachmentParameteriv(target, GL_DEPTH_ATTACHMENT,
                                                       GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &kind);
            if (kind != GL_TEXTURE) return false;
            glGetNamedFramebufferAttachmentParameteriv(target, GL_DEPTH_ATTACHMENT,
                                                       GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &depth);
            glNamedFramebufferTexture(screen, GL_DEPTH_ATTACHMENT, depth, 0);
            if (glCheckNamedFramebufferStatus(screen, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            {
                glNamedFramebufferTexture(screen, GL_DEPTH_ATTACHMENT, 0, 0);
                return false;
            }
        }
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, screen);
        glEnable(GL_SCISSOR_TEST);
        glScissor(x0, y0, dx, dy);
        const GLfloat black[4]{};
        int slot = index * variants;
        for (GLuint depth : {live, atlas, fixed})
        {
            glBindTextureUnit(unit, depth);
            glClearBufferfv(GL_COLOR, 0, black);
            draw();
            queue(hdr, slot++);
        }
        glBindTextureUnit(unit, live);
        glScissor(box[0], box[1], box[2], box[3]);
        glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target);
        glNamedFramebufferTexture(screen, GL_DEPTH_ATTACHMENT, 0, 0);
        return true;
    }

    // The session owns slot order. All copies precede this command and the next
    // display can immediately reuse the strip. Only measured slots are decoded.
    void submit(int slot)
    {
        GLint saved = 0;
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &saved);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pack[slot]);
        glGetTextureSubImage(strip, 0, 0, 0, 0, side, rows, 1, GL_RGBA, GL_FLOAT, sizeof(pixels), nullptr);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, saved);
        done[slot] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    }

    bool collect(int slot, bool wait)
    {
        auto& fence = done[slot];
        if (fence)
        {
            if (!wait && glClientWaitSync(fence, 0, 0) == GL_TIMEOUT_EXPIRED) return false;
            glDeleteSync(fence);
            fence = nullptr;
        }
        // This can block only on a full ring, a teardown or a failed fence.
        glGetNamedBufferSubData(pack[slot], 0, sizeof(pixels), pixels.data());
        return true;
    }

    float mean(int index, int patch) const
    {
        const auto& p = pixels[index][patch];
        float y = 0;
        for (int k = 0; k < side*side*4; k += 4)
            y += 0.2126f*p[k] + 0.7152f*p[k+1] + 0.0722f*p[k+2];
        return y / float(side*side);
    }
};
}
