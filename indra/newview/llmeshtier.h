// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// The two request tiers of the mesh repository (owner, 2026-11-28: "self avatar and self clothing first, then the
// rest"), as pure code with no viewer libraries, so that a standalone test can check it, see
// indra/newview/tests/llmeshtier_test.cpp.
//
//   Tier 1: the agent's own avatar and everything attached to it: any object, at any depth, whose chain of
//           parents reaches the agent's avatar (rigged and unrigged attachments, HUDs, child prims of a linkset,
//           animesh attached to self).  Header, LODs and skin of such a mesh.
//   Tier 2: everything else, ordered by the score the repository computes.

#ifndef LL_LLMESHTIER_H
#define LL_LLMESHTIER_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>

namespace LLMeshTier
{
    // At most this many requests are in flight at once (owner, 2026-11-28; it replaces the high-water mark of about
    // 80).  The rest wait in the viewer's own list, where the priority still counts.
    constexpr std::size_t HANDOFF_CAP = 20;

    // The most requests that are handed over and not finished (in flight, plus the backlog in the repo thread's
    // queues): the 20 in flight and a backlog of max(20, 2 * connection limit), so that the pipeline (2 * the
    // connection limit of the policy class, depth 5) stays full at a low frame rate.
    constexpr std::size_t handOffCap(std::size_t connection_limit)
    {
        const std::size_t backlog = 2 * connection_limit > HANDOFF_CAP ? 2 * connection_limit : HANDOFF_CAP;
        return HANDOFF_CAP + backlog;
    }

    // A chain of parents longer than this is not followed (a cycle cannot be ruled out in the scene graph).
    constexpr int MAX_PARENT_DEPTH = 32;

    // True if one of the ancestors of the object is the agent's own avatar.  parent(node) gives the parent
    // (nullptr at the top); is_self_avatar(node) says whether a node is the agent's own avatar.  An attachment's
    // root is a child of the avatar, a HUD attachment too, and the child prims of a linkset reach it through the
    // root, so one walk up the chain covers all of them.
    template <class Node, class ParentFn, class SelfAvatarFn>
    bool isUnderSelf(const Node* node, ParentFn parent, SelfAvatarFn is_self_avatar)
    {
        const Node* up = node ? parent(node) : nullptr;
        for (int depth = 0; up && depth < MAX_PARENT_DEPTH; ++depth, up = parent(up))
        {
            if (is_self_avatar(up))
            {
                return true;
            }
        }
        return false;
    }

    // A mesh request that was handed over to the repo thread no longer has a pending request on the main thread to
    // carry a tier change: when an own object joins it (or becomes own), it is promoted in the repo thread's queues,
    // once per entry.
    constexpr bool shouldPromote(bool handed_over, bool own, bool already_promoted)
    {
        return handed_over && own && !already_promoted;
    }

    // What the order of the pending list depends on.
    struct Rank
    {
        bool own;           // tier 1
        float score;        // greater first within a tier
        std::uint64_t seq;  // arrival order: the tie-break, so the order is stable within a tier
    };

    // True if a goes before b: tier 1 before tier 2 whatever the scores, then the greater score, then the earlier
    // arrival.  A strict weak ordering (and a total one, as seq is unique).
    inline bool before(const Rank& a, const Rank& b)
    {
        if (a.own != b.own)
        {
            return a.own;
        }
        if (a.score != b.score)
        {
            return a.score > b.score;
        }
        return a.seq < b.seq;
    }

    // How many requests to hand over now: every tier-1 request that waits (they never wait for a free place), and
    // as many others as the cap leaves free (active = requests already handed over and not finished).
    constexpr std::size_t handOffCount(std::size_t own_waiting, std::size_t cap, std::size_t active)
    {
        return own_waiting + (cap > active ? cap - active : 0);
    }

    // Puts the first 'count' of [first, last) in order (partial sort), the rest in no order.  rank(element) gives
    // its Rank.
    template <class It, class RankFn>
    void orderForHandOff(It first, It last, std::size_t count, RankFn rank)
    {
        const std::size_t n = static_cast<std::size_t>(last - first);
        if (count > n)
        {
            count = n;
        }
        if (count == 0)
        {
            return;
        }
        std::partial_sort(first, first + static_cast<std::ptrdiff_t>(count), last,
                          [&rank](const auto& a, const auto& b) { return before(rank(a), rank(b)); });
    }

    // A queue that serves tier 1 first and keeps arrival order inside each tier.  T needs a bool member mOwn.
    // Same use as std::queue / std::deque for the repository's call sites.  Not thread safe: the caller's lock
    // (LLMeshRepoThread::mMutex) guards it.
    template <class T>
    class OwnFirstQueue
    {
    public:
        void push(const T& req) { (req.mOwn ? mOwn : mOther).push_back(req); }
        void push_back(const T& req) { push(req); }
        template <class... Args>
        void emplace_back(Args&&... args) { push(T(std::forward<Args>(args)...)); }

        bool empty() const { return mOwn.empty() && mOther.empty(); }
        std::size_t size() const { return mOwn.size() + mOther.size(); }
        bool hasOwn() const { return !mOwn.empty(); }

        // the first request of tier 1, else the first of tier 2
        T& front() { return mOwn.empty() ? mOther.front() : mOwn.front(); }
        const T& front() const { return mOwn.empty() ? mOther.front() : mOwn.front(); }
        void pop() { (mOwn.empty() ? mOther : mOwn).pop_front(); }
        void pop_front() { pop(); }

        // true if the first request of either tier matches (the ones a pass would serve next)
        template <class Pred>
        bool anyFront(Pred pred) const
        {
            return (!mOwn.empty() && pred(mOwn.front())) || (!mOther.empty() && pred(mOther.front()));
        }

        template <class Pred>
        std::size_t countIf(Pred pred) const
        {
            return static_cast<std::size_t>(std::count_if(mOwn.begin(), mOwn.end(), pred)
                                            + std::count_if(mOther.begin(), mOther.end(), pred));
        }

        template <class Pred>
        bool anyOf(Pred pred) const
        {
            return std::any_of(mOwn.begin(), mOwn.end(), pred) || std::any_of(mOther.begin(), mOther.end(), pred);
        }

        // Moves the tier-2 requests that match to the end of tier 1 (their order kept), returns how many.
        template <class Pred>
        std::size_t promoteIf(Pred pred)
        {
            std::size_t moved = 0;
            for (auto it = mOther.begin(); it != mOther.end();)
            {
                if (pred(*it))
                {
                    T req = *it;
                    req.mOwn = true;
                    mOwn.push_back(std::move(req));
                    it = mOther.erase(it);
                    ++moved;
                }
                else
                {
                    ++it;
                }
            }
            return moved;
        }

    private:
        std::deque<T> mOwn;
        std::deque<T> mOther;
    };
}

#endif // LL_LLMESHTIER_H
