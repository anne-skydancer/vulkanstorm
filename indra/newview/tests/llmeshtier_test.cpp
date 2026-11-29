// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Standalone checks of llmeshtier.h (no viewer libraries):
//   g++ -std=c++20 -Wall -Wextra -Werror -I indra/newview indra/newview/tests/llmeshtier_test.cpp
// Tier 1 (the agent's own avatar and its attachments) before tier 2 whatever the scores, stable inside a tier,
// the hand-off cap, the own-first queue, and the detection of own objects through the chain of parents.

#include "llmeshtier.h"

#include <cstdio>
#include <vector>

namespace
{
    int failures = 0;

    void check(bool cond, const char* what)
    {
        if (!cond)
        {
            std::printf("FAIL %s\n", what);
            ++failures;
        }
    }

    struct Req
    {
        LLMeshTier::Rank rank;
        int id;
    };

    struct Q
    {
        bool mOwn;
        int mId;
    };

    // a fake scene: an object with a parent and a flag for "this is the agent's avatar"
    struct Obj
    {
        const Obj* parent;
        bool selfAvatar;
    };

    bool under_self(const Obj* o)
    {
        return LLMeshTier::isUnderSelf(o, [](const Obj* n) { return n->parent; },
                                       [](const Obj* n) { return n->selfAvatar; });
    }

    std::vector<Req> sample()
    {
        return {
            {{false, 9.f, 0}, 0}, {{false, 5.f, 1}, 1}, {{true, 0.f, 2}, 2}, {{false, 9.f, 3}, 3},
            {{true, -1.f, 4}, 4}, {{true, 7.f, 5}, 5}, {{false, 5.f, 6}, 6}, {{false, 1.f, 7}, 7},
        };
    }

    bool ids_are(const std::vector<Req>& v, const std::vector<int>& want)
    {
        for (std::size_t i = 0; i < want.size(); ++i)
        {
            if (i >= v.size() || v[i].id != want[i])
            {
                return false;
            }
        }
        return true;
    }

    const auto rank_of = [](const Req& r) { return r.rank; };
}

int main()
{
    using namespace LLMeshTier;

    // detection: own avatar, a stranger's avatar, rezzed prims
    const Obj self_av{nullptr, true};
    const Obj other_av{nullptr, false};
    const Obj unrigged_attachment{&self_av, false};
    const Obj rigged_attachment{&self_av, false};
    const Obj hud{&self_av, false};
    // a chain deeper than the bound is not followed
    std::vector<Obj> chain;
    chain.reserve(MAX_PARENT_DEPTH + 8);
    chain.push_back({nullptr, true});
    for (int i = 0; i < MAX_PARENT_DEPTH + 6; ++i)
    {
        chain.push_back({&chain.back(), false});
    }
    const Obj child_prim{&unrigged_attachment, false};
    const Obj grandchild_prim{&child_prim, false};
    const Obj animesh_child{&rigged_attachment, false};
    const Obj others_attachment{&other_av, false};
    const Obj others_child{&others_attachment, false};
    const Obj rezzed_prim{nullptr, false};
    const Obj rezzed_child{&rezzed_prim, false};
    check(under_self(&unrigged_attachment), "a child of the self avatar is tier 1 (chain walk, depth 1)");
    check(under_self(&rigged_attachment), "a second child of the self avatar is tier 1 (chain walk, depth 1)");
    check(under_self(&hud), "a third child of the self avatar is tier 1 (chain walk, depth 1)");
    check(under_self(&chain[MAX_PARENT_DEPTH]), "an ancestor at the depth bound is still found");
    check(!under_self(&chain.back()), "a chain deeper than the bound is not followed, so it ends");
    check(under_self(&child_prim), "a child prim of an attachment is tier 1");
    check(under_self(&grandchild_prim), "a deeper child prim is tier 1");
    check(under_self(&animesh_child), "a grandchild reached through a second child is tier 1 (chain walk, depth 2)");
    check(!under_self(&others_attachment), "an attachment of another avatar is tier 2");
    check(!under_self(&others_child), "a child prim of another avatar's attachment is tier 2");
    check(!under_self(&rezzed_prim), "a rezzed prim is tier 2");
    check(!under_self(&rezzed_child), "a child of a rezzed prim is tier 2");
    check(!under_self(&other_av), "another avatar is tier 2");
    check(!under_self(nullptr), "no object is tier 2");

    // order: tier 1 first whatever the score, then the score, then arrival
    std::vector<Req> v = sample();
    orderForHandOff(v.begin(), v.end(), v.size(), rank_of);
    check(ids_are(v, {5, 2, 4, 0, 3, 1, 6, 7}), "tier 1 first by score, then tier 2 by score, ties by arrival");

    // a partial order: only the first 'count' are placed, and they are the right ones
    std::vector<Req> w = sample();
    orderForHandOff(w.begin(), w.end(), 4, rank_of);
    check(ids_are(w, {5, 2, 4, 0}), "a partial order places the first ones in order");
    std::vector<Req> z = sample();
    orderForHandOff(z.begin(), z.end(), 0, rank_of);
    check(ids_are(z, {0, 1, 2, 3, 4, 5, 6, 7}), "a count of 0 leaves the list as it is");
    orderForHandOff(w.begin(), w.end(), 100, rank_of);
    check(ids_are(w, {5, 2, 4, 0, 3, 1, 6, 7}), "a count above the size is clamped");

    // the cap
    check(handOffCount(0, HANDOFF_CAP, 0) == 20, "an empty pipe takes the cap");
    check(handOffCount(0, HANDOFF_CAP, 8) == 12, "the free places are the cap minus the active ones");
    check(handOffCount(0, HANDOFF_CAP, 20) == 0, "a full pipe takes no tier-2 request");
    check(handOffCount(0, HANDOFF_CAP, 500) == 0, "an overfull pipe takes none, without wrapping");
    check(handOffCount(3, HANDOFF_CAP, 20) == 3, "tier 1 never waits for a free place");
    check(handOffCount(3, HANDOFF_CAP, 15) == 8, "tier 1 and the free places for the others");
    check(HANDOFF_CAP == 20, "the cap is 20");
    check(handOffCap(0) == 40 && handOffCap(10) == 40 && handOffCap(10) == HANDOFF_CAP + 20, "the backlog is at least 20");
    check(handOffCap(32) == 20 + 64, "the backlog is twice the connection limit when that is more than 20");
    // slot accounting: in flight plus the runnable part of the queues, delayed ones take no place
    {
        OwnFirstQueue<Q> backlog;
        for (int i = 0; i < 30; ++i)
        {
            backlog.push({i % 3 == 0, i});   // ids that are multiples of 5 stand for delayed requests
        }
        const std::size_t runnable = backlog.countIf([](const Q& r) { return r.mId % 5 != 0; });
        check(runnable == 24, "countIf leaves the delayed requests out");
        check(handOffCount(0, handOffCap(16), 20 + runnable) == 52 - 44, "the free places count in flight and the runnable backlog only");
        check(handOffCount(0, handOffCap(16), 20 + backlog.size()) == 52 - 50, "counting the delayed ones would take places they do not use");
    }

    // the own-first queue
    OwnFirstQueue<Q> q;
    check(q.empty() && q.size() == 0 && !q.hasOwn(), "a new queue is empty");
    q.push({false, 1});
    q.push({false, 2});
    q.push({true, 3});
    q.push({false, 4});
    q.push({true, 5});
    check(q.size() == 5 && q.hasOwn(), "the queue counts both tiers");
    check(q.anyOf([](const Q& r) { return r.mId == 4; }), "anyOf sees tier 2");
    check(q.anyOf([](const Q& r) { return r.mId == 5; }), "anyOf sees tier 1");
    check(q.anyFront([](const Q& r) { return r.mId == 3; }) && q.anyFront([](const Q& r) { return r.mId == 1; }),
          "anyFront sees the first request of each tier");
    check(!q.anyFront([](const Q& r) { return r.mId == 4; }) && !q.anyFront([](const Q& r) { return r.mId == 5; }),
          "anyFront does not look behind the fronts");
    check(q.countIf([](const Q& r) { return r.mId != 2; }) == 4, "countIf counts both tiers (delayed ones left out)");
    int order[5];
    for (int i = 0; i < 5; ++i)
    {
        order[i] = q.front().mId;
        q.pop();
    }
    check(order[0] == 3 && order[1] == 5 && order[2] == 1 && order[3] == 2 && order[4] == 4,
          "the queue serves tier 1 first, arrival order inside a tier");
    check(q.empty(), "the queue is empty after its last pop");

    // a retry is a copy of the failed request: it keeps its tier, so a tier-1 retry goes before waiting tier-2 ones
    q.push({false, 30});
    Q failed{true, 31};
    q.push(Q(failed));   // the retry of a tier-1 request, queued again behind a tier-2 one
    check(q.front().mId == 31 && q.front().mOwn, "a retry keeps its tier and goes first");
    q.pop();
    q.pop();

    q.push({false, 10});
    q.push({false, 11});
    q.push({false, 12});
    q.push({true, 13});
    check(q.promoteIf([](const Q& r) { return r.mId == 11 || r.mId == 12; }) == 2, "promote moves what matches");
    int got[4];
    for (int i = 0; i < 4; ++i)
    {
        got[i] = q.front().mId;
        q.pop();
    }
    check(got[0] == 13 && got[1] == 11 && got[2] == 12 && got[3] == 10,
          "a promoted request goes behind the tier-1 ones already queued");
    q.emplace_back(Q{true, 20});
    q.push_back(Q{false, 21});
    check(q.front().mId == 20 && q.size() == 2, "emplace_back and push_back follow the tier");

    {
        // promoteOwn promotes the header, LOD and skin queues of one mesh with the same predicate: the three kinds of
        // queue move for the mesh and not for another one
        OwnFirstQueue<Q> header_q, lod_q, skin_q;
        for (OwnFirstQueue<Q>* queue : {&header_q, &lod_q, &skin_q})
        {
            queue->push({false, 1});
            queue->push({false, 2});
        }
        const auto same_mesh = [](const Q& r) { return r.mId == 2; };
        std::size_t moved = header_q.promoteIf(same_mesh) + lod_q.promoteIf(same_mesh) + skin_q.promoteIf(same_mesh);
        check(moved == 3, "one request of the mesh moves in each of the three queues");
        check(header_q.front().mId == 2 && lod_q.front().mId == 2 && skin_q.front().mId == 2,
              "the promoted request of the mesh goes first");
        header_q.pop();
        check(header_q.front().mId == 1 && header_q.promoteIf(same_mesh) == 0, "the other mesh stays in tier 2");
        check(header_q.promoteIf(same_mesh) == 0, "promoting again moves nothing (idempotent)");
    }

    if (failures == 0)
    {
        std::printf("llmeshtier_test: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
