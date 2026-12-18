// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <iosfwd>

class LLDrawable;
class LLGLSLShader;
namespace render_extract
{
// Optional main-view capture only. The caller submits the real light exactly once.
// A diagnostic replay always targets a private framebuffer.
std::ostream* avatarTrace(unsigned& display) noexcept;
std::ostream* wholeTrace(unsigned& display) noexcept;
void finishWholeAvatar(unsigned texture);
void beginAvatarLights(int width, int height, const float* view, unsigned texture);
void endAvatarLights(unsigned texture);
void drainAvatarLights();
void compareAvatarLight(const LLDrawable* lamp, LLGLSLShader& shader,
                        void (*draw)(void*), void* context);

template<class Draw>
void avatarLight(bool watch, const LLDrawable* lamp, LLGLSLShader& shader, Draw draw)
{
    draw();
    if (watch)
        compareAvatarLight(lamp, shader, [](void* ctx) { (*static_cast<Draw*>(ctx))(); }, &draw);
}
}
