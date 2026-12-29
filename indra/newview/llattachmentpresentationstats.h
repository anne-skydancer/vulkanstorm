// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llattachmentpresentation.h"
#include <array>
#include <chrono>
#include <cstdint>

namespace LLAttachmentPresentation
{
namespace Detail
{
using Frame = std::uint32_t;

inline bool worldView(bool world_camera, bool shadow, bool reflection, bool hud, bool impostor)
{
    return world_camera && !shadow && !reflection && !hud && !impostor;
}

// Count frames with positive evidence, never individual faces or render passes.
struct Stamp
{
    Frame last = 0;
    Frame count = 0;
    bool at(Frame frame) const { return count && last == frame; }
    bool mark(Frame frame)
    {
        if (at(frame)) return false;
        last = frame;
        ++count;
        return true;
    }
};

struct Bridges
{
    Frame frame = 0;
    unsigned roots = 0;
    unsigned present = 0;
    unsigned enabled = 0;
    unsigned stamped = 0;
    bool truncated = false;
    bool loaded = false;
    bool wearer_stamped = false;
};

enum class Route : unsigned { None, Direct, Fresh, Retained, UnknownImage };
enum class Gap : unsigned { None, NoView, Loading, NoRoots, NoBridge, Disabled, Skipped, Unstamped, Unknown };

struct Evidence
{
    Stamp direct, image, billboard, skipped;
    // First rigged world submission for this avatar registration. A rig
    // in an impostor counts only when the billboard itself was displayed.
    Frame first_rig_ms = UINT32_MAX;
    Frame fresh = 0;
    Frame retained = 0;
    Frame with_rig = 0;
    bool image_has_rig = false;
    Route billboard_route = Route::None;
    Skip first_skip = Skip::None;
    Bridges bridges;

    void skip(Frame frame, Skip why)
    {
        skipped.mark(frame);
        if (first_skip == Skip::None) first_skip = why;
    }

    void madeImage(Frame frame, bool rig)
    {
        image.mark(frame);
        image_has_rig = rig;
    }

    void display(Frame frame)
    {
        if (!billboard.mark(frame)) return;
        if (!image.count) billboard_route = Route::UnknownImage;
        else if (image.at(frame))
        {
            ++fresh;
            billboard_route = Route::Fresh;
        }
        else
        {
            ++retained;
            billboard_route = Route::Retained;
        }
        if (image_has_rig) ++with_rig;
    }

    Route route(Frame frame) const
    {
        if (direct.at(frame)) return Route::Direct;
        return billboard.at(frame) ? billboard_route : Route::None;
    }

    // First missing prerequisite in the sampled state, never a claim about
    // occlusion or pixels. An impostor draw can itself have no rigged content.
    Gap gap(Frame frame, bool have_view) const
    {
        if (!have_view) return Gap::NoView;
        if (route(frame) != Route::None) return Gap::None;
        if (!bridges.loaded) return Gap::Loading;
        if (bridges.truncated || bridges.frame != frame) return Gap::Unknown;
        if (!bridges.roots) return Gap::NoRoots;
        if (!bridges.present) return Gap::NoBridge;
        if (!bridges.enabled) return Gap::Disabled;
        if (skipped.at(frame)) return Gap::Skipped;
        if (!bridges.wearer_stamped) return Gap::Unstamped;
        return Gap::Unknown;
    }
};

// Only registered remote wearers occupy a slot. No scan across the population,
// allocation, eviction or dereference of an identity from a render callback.
struct Table
{
    using Clock = std::chrono::steady_clock;
    Clock::time_point epoch = Clock::now();
    struct Slot { const void* key = nullptr; Evidence value; };
    std::array<Slot, 2048> slots{};
    Stamp views;
    bool active = true;

    void firstRig(Evidence& e)
    {
        if (e.first_rig_ms == UINT32_MAX && (e.direct.count || e.with_rig))
            e.first_rig_ms = static_cast<Frame>(
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - epoch).count());
    }

    Slot* find(const void* key, bool insert = false)
    {
        if (!key) return nullptr;
        auto index = reinterpret_cast<std::uintptr_t>(key) >> 4;
        index ^= index >> 11;
        index ^= index >> 7;
        Slot* free_slot = nullptr;
        for (unsigned i = 0; i < 16; ++i)
        {
            Slot& slot = slots[(index + i) % slots.size()];
            if (slot.key == key) return &slot;
            if (!slot.key && !free_slot) free_slot = &slot;
        }
        return insert ? free_slot : nullptr;
    }

    void arrive(const void* key)
    {
        if (Slot* slot = find(key, true)) *slot = Slot{key, {}};
    }

    void forget(const void* key)
    {
        if (Slot* slot = find(key)) slot->key = nullptr;
    }
};
}
}
