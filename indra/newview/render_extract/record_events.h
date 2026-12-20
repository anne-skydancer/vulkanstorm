// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class LLViewerObject;

namespace render_extract::records
{
// The M5 display installs this listener only on its own thread. Never
// inspect a half-constructed object or keep it alive via a queued pointer.
enum class Event
{
    birth, death, move, look, material, geometry, skin, parent, visibility, rebuild, faces,
    faceMedia, parcelMedia, diffuseMedia, mediaFlags
};
using Listener = void (*)(LLViewerObject&,Event) noexcept;
inline thread_local Listener listen = nullptr;
// Texture resolution can mutate the shared base without changing any TE.
using BindingListener = void (*)(LLViewerObject&,unsigned char) noexcept;
inline thread_local BindingListener bindingChanged = nullptr;
inline void note(LLViewerObject* object, Event event) noexcept
{
    if (listen && object) listen(*object,event);
}
}
