// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace LLAttachmentIdentity
{
    inline constexpr std::uint32_t NONE = 0xffffffffu;
    inline constexpr std::uint32_t PACKET_MASK = 0x00ffffffu;
    inline constexpr std::uint32_t REORDER_WINDOW = 65536u;

    // The circuit wraps at 24 bits. Keep the viewer's bounded reordering
    // window so a long-idle object can receive updates again.
    constexpr bool older(std::uint32_t packet, std::uint32_t latest)
    {
        return packet != NONE && latest != NONE && packet != latest &&
               ((latest - packet) & PACKET_MASK) < REORDER_WINDOW;
    }

    constexpr bool isItemField(std::string_view field)
    {
        const auto start = field.find_first_not_of(" \t\r\n");
        if (start == std::string_view::npos) return false;
        field.remove_prefix(start);
        return field.substr(0, field.find_first_of(" \t\r\n")) == "AttachItemID";
    }

    // NameValuePair addresses a task UUID. A task may still be waiting for
    // its object update or cached parent. Keep only the identity field and
    // consume it once, after the root has acquired its actual parent.
    template<class Id>
    class PendingPairs
    {
    public:
        struct Pair
        {
            std::uint32_t packet = NONE;
            std::string field; // empty is an explicit removal
        };

        void visit(const void* region_instance, double start)
        {
            if (mRegion != region_instance || mStart != start)
            {
                mPairs.clear();
                mRegion = region_instance;
                mStart = start;
            }
        }

        void leave(const void* region_instance)
        {
            if (mRegion == region_instance) visit(nullptr, 0.);
        }

        void forget(const Id& root) { if (!mPairs.empty()) mPairs.erase(root); }
        bool empty() const { return mPairs.empty(); }

        bool superseded(const Id& root, std::uint32_t packet) const
        {
            const auto it = mPairs.find(root);
            return it != mPairs.end() && older(packet, it->second.packet);
        }

        void remember(const Id& root, std::uint32_t packet, const std::string& field)
        {
            if (!mRegion || packet == NONE || field.size() > 256) return;
            auto it = mPairs.find(root);
            if (it != mPairs.end())
            {
                if (!older(packet, it->second.packet)) it->second = {packet, field};
                return;
            }
            if (mPairs.size() >= 256)
            {
                // Discard the most distant observation first. Never evict
                // another root simply because its attachment point matches.
                auto oldest = mPairs.begin();
                for (auto entry = mPairs.begin(); entry != mPairs.end(); ++entry)
                    if (((packet - entry->second.packet) & PACKET_MASK) >
                        ((packet - oldest->second.packet) & PACKET_MASK)) oldest = entry;
                mPairs.erase(oldest);
            }
            mPairs.emplace(root, Pair{packet, field});
        }

        Pair take(const Id& root, std::uint32_t received)
        {
            if (mPairs.empty() || received == NONE) return {};
            auto node = mPairs.extract(root);
            if (node.empty()) return {};
            const auto packet = node.mapped().packet;
            if (packet != received && !older(packet, received) && !older(received, packet)) return {};
            return std::move(node.mapped());
        }

    private:
        const void* mRegion = nullptr; // identity only, never dereferenced
        double mStart = 0.;
        std::map<Id, Pair> mPairs;
    };

    // Viewer thread only, shared by message dispatch, adoption and retirement.
    template<class Id>
    PendingPairs<Id>& pending()
    {
        static PendingPairs<Id> pairs;
        return pairs;
    }
}
