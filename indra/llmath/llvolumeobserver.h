// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class LLVolume;

namespace llvolume_observer
{
// A shared volume can change without a setter on any of its other users.
// The callback only queues notifications on the display owner. Worker
// decoding and viewers without the experiment have no listener.
enum class Change { faces, tangents, asset };
using Notify = void (*)(const LLVolume*,Change) noexcept;
inline thread_local Notify notify = nullptr;
inline void changed(const LLVolume* volume,Change kind) noexcept
{
    if (notify) notify(volume,kind);
}
}
