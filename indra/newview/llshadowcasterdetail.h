// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llprojectorshadowpool.h"

namespace llprojectorpool
{
// The tile graph changes as each fixed view is drawn. The scene sees only
// the net difference at its next preparation. Remember the applied count
// once per changed object, without holding drawables or visiting idle tiles.
class CasterDetail
{
    PinBook mRequested;
    std::map<Id128, uint32_t> mBefore;

    void dropped(const std::vector<Id128>& ids)
    {
        for (const auto& id : ids) mBefore.try_emplace(id, mRequested.refs(id) + 1);
    }

public:
    void beginRender(uint32_t tile) { mRequested.beginRender(tile); }
    void touch(uint32_t tile, const Id128& id)
    {
        if (mRequested.touch(tile, id)) mBefore.try_emplace(id, mRequested.refs(id) - 1);
    }
    void endRender(uint32_t tile) { dropped(mRequested.endRender(tile)); }
    void releaseTile(uint32_t tile) { dropped(mRequested.releaseTile(tile)); }

    // Unlink cancels any outstanding request, even a release queued after
    // the last tile went away. Return only counters already on this object.
    uint32_t forget(const Id128& id)
    {
        const auto requested = mRequested.forget(id);
        auto it = mBefore.find(id);
        if (it == mBefore.end()) return requested;
        const auto applied = it->second;
        mBefore.erase(it);
        return applied;
    }

    // The caller resolves the ID once and changes the live counters. A
    // rejected caster has already given up its pins and may be rediscovered.
    template<class Apply>
    void prepare(Apply apply)
    {
        while (!mBefore.empty())
        {
            const auto it = mBefore.begin();
            const Id128 id = it->first;
            const auto applied = it->second;
            mBefore.erase(it);
            const auto requested = mRequested.refs(id);
            if (applied != requested && !apply(id, applied, requested)) mRequested.forget(id);
        }
    }

    size_t pinnedObjects() const { return mRequested.pinnedObjects(); }
    std::vector<Id128> pinnedIds() const { return mRequested.pinnedIds(); }
};
}
