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
    const Obj child_prim{&unrigged_attachment, false};
    const Obj grandchild_prim{&child_prim, false};
    const Obj animesh_child{&rigged_attachment, false};
    const Obj others_attachment{&other_av, false};
    const Obj others_child{&others_attachment, false};
    const Obj rezzed_prim{nullptr, false};
    const Obj rezzed_child{&rezzed_prim, false};
    check(under_self(&unrigged_attachment), "an unrigged attachment is tier 1");
    check(under_self(&rigged_attachment), "a rigged attachment is tier 1");
    check(under_self(&hud), "a HUD attachment is tier 1");
    check(under_self(&child_prim), "a child prim of an attachment is tier 1");
    check(under_self(&grandchild_prim), "a deeper child prim is tier 1");
    check(under_self(&animesh_child), "a prim of an animesh attached to self is tier 1");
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
    int order[5];
    for (int i = 0; i < 5; ++i)
    {
        order[i] = q.front().mId;
        q.pop();
    }
    check(order[0] == 3 && order[1] == 5 && order[2] == 1 && order[3] == 2 && order[4] == 4,
          "the queue serves tier 1 first, arrival order inside a tier");
    check(q.empty(), "the queue is empty after its last pop");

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

    if (failures == 0)
    {
        std::printf("llmeshtier_test: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
