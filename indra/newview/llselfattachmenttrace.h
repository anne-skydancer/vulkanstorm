// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "lluuid.h"
#include <array>
#include <cstdint>
#include <ostream>

class LLViewerObject;

// Development evidence only. Called on the viewer thread by outfit, object
// and message callbacks. The viewer runs a single login per process. Never
// retain object pointers or print names, UUIDs, network addresses or payloads.
namespace LLSelfAttachmentTrace
{
enum class Event
{
    Queue, Refresh, Coalesce, Recent, Send, NoItem, Expire, Withdraw,
    Child, Deferred, Joint, Replace, BindFailed, Register, Arrive, Detach, Retire,
    Full, Compressed, Cached, StaleFull, StaleCompressed, Pair, RemovePair, Count
};

class Session
{
    // Independent sequential aliases. A collision never joins two UUIDs.
    struct Aliases
    {
        struct Slot { LLUUID id; unsigned number = 0; };
        std::array<Slot, 256> slots{};
        unsigned count = 0;

        unsigned get(const LLUUID& id)
        {
            if (id.isNull()) return 0;
            auto index = id.getDigest64() % slots.size();
            while (slots[index].number)
            {
                if (slots[index].id == id) return slots[index].number;
                index = (index + 1) % slots.size();
            }
            if (count == slots.size() / 2) return 0;
            slots[index] = {id, ++count};
            return count;
        }
    };

    struct Entry
    {
        std::uint64_t ms;
        Event kind;
        unsigned item, root, value;
    };

public:
    static constexpr unsigned LIMIT = 768;
    static constexpr unsigned BATCH = 24;

    bool stopped() const { return mOverflow; }

    void add(double now, Event kind, const LLUUID& item, const LLUUID& root,
             unsigned value, const LLUUID& metadata)
    {
        if (mOverflow) return;
        const auto i = mItems.get(item);
        const auto r = mRoots.get(root);
        const auto nv = mItems.get(metadata);
        if ((!i && !item.isNull()) || (!r && !root.isNull()) || (!nv && !metadata.isNull()))
        {
            mOverflow = true;
            return;
        }
        // Metadata rows show the bound item and the current AttachItemID.
        // Repeated identical full updates must not exhaust the trace.
        if (kind >= Event::Full)
        {
            if (kind <= Event::Cached && mLastMetadata[r] == nv + 1) return;
            mLastMetadata[r] = nv + 1;
            value = nv;
        }
        if (mCount == LIMIT || mPending == BATCH)
        {
            mOverflow = true;
            return;
        }
        if (mCount == 0) mStart = now;
        if (!mPending) mSince = now;
        const auto ms = now > mStart ? static_cast<std::uint64_t>((now - mStart) * 1000.) : 0;
        mRows[mPending++] = {ms, kind, i, r, value};
        ++mCount;
    }

    bool pending() const { return mPending || (mOverflow && !mReported); }
    bool due(double now) const { return mOverflow || mPending >= BATCH || now - mSince >= 1.; }

    void write(std::ostream& out)
    {
        static constexpr const char* labels[] = {
            "queue", "refresh", "coalesce", "recent", "send", "no_item", "expire", "withdraw",
            "child", "deferred", "joint", "replace", "bind_failed", "register", "arrive", "detach", "retire",
            "full", "compressed", "cached", "stale_full", "stale_compressed", "pair", "remove_pair"
        };
        static_assert(std::size(labels) == static_cast<unsigned>(Event::Count));
        out << "self_attachment first=" << mCount - mPending + 1 << " overflow=" << mOverflow
            << " ms:event:item:root:value";
        for (unsigned j = 0; j < mPending; ++j)
        {
            const auto& row = mRows[j];
            out << ' ' << row.ms << ':' << labels[static_cast<unsigned>(row.kind)]
                << ':' << row.item << ':' << row.root << ':' << row.value;
        }
        mPending = 0;
        mReported = mOverflow;
    }

private:
    Aliases mItems, mRoots;
    std::array<unsigned, 129> mLastMetadata{};
    std::array<Entry, BATCH> mRows{};
    double mStart = 0., mSince = 0.;
    unsigned mCount = 0, mPending = 0;
    bool mOverflow = false, mReported = false;
};

void record(Event kind, const LLUUID& item, const LLUUID& root = {}, unsigned value = 0,
            const LLUUID& metadata = {});
void metadata(const LLViewerObject& object, Event kind);
}
