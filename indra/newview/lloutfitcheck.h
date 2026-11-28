// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// The pure rules of the outfit check (LLAttachmentsMgr::checkOutfit), with no viewer libraries, so that a
// standalone test can check them, see indra/newview/tests/lloutfitcheck_test.cpp.
//
// Owner requirement (2026-11-28): own attachments get rezzed with the own avatar and are not lost along the way.
//
//  - A "phantom" is an attachment object the viewer still holds in its list of worn attachments although the
//    region the avatar is in does not have it on the avatar (a leftover of an earlier region).  An object is
//    really worn only if the current region announced it (sent an object update for it) after the last
//    region change began.  The start time rules out a return to the region that created the phantom (A to B
//    to A); the host rules out late updates from the old region.
//  - A missing item is asked for in rounds: round 1 asks again (ADD), the next rounds take the item off and wear
//    it again by item.  At most 3 rounds per item per arrival, 10 s apart, then the item is refused.

#ifndef LL_LLOUTFITCHECK_H
#define LL_LLOUTFITCHECK_H

namespace LLOutfitCheck
{
    constexpr int    MAX_ROUNDS = 3;                // per item per arrival
    constexpr double ROUND_SPACING = 10.0;          // seconds between two rounds of one item
    constexpr double QUIET_AFTER_ARRIVAL = 5.0;     // earliest check after an arrival
    constexpr double QUIET_AFTER_ATTACHMENT = 2.0;  // no attachment arrived for this long
    constexpr double LATEST_CHECK = 15.0;           // the check runs at the latest this long after the arrival
    constexpr double GATE_LIMIT = 30.0;             // a held teleport asks the user after this long

    // The object is in the avatar's list, the current region announced it (host), and after the last region
    // change began (time).  All times are seconds on one clock.
    constexpr bool isReallyWorn(bool in_list, bool announced_by_current_host,
                                double last_update_time, double region_change_start)
    {
        return in_list && announced_by_current_host && last_update_time >= region_change_start;
    }

    // May the check run now?  arm_time: when it was armed (arrival); last_arrival_time: when the last
    // attachment arrived.
    constexpr bool quietWindowOpen(double now, double arm_time, double last_arrival_time)
    {
        const double since_arm = now - arm_time;
        return since_arm >= LATEST_CHECK
            || (since_arm >= QUIET_AFTER_ARRIVAL && now - last_arrival_time >= QUIET_AFTER_ATTACHMENT);
    }

    enum class Action { Wait, Add, Rewear, Refuse };

    struct RetryState
    {
        int    rounds = 0;          // rounds started
        double last_round = 0.0;    // time the last round started
        bool   expired = false;     // the request of the last round expired: the round failed, no need to wait
        bool   refused = false;
    };

    // What to do next for an item that is still missing.
    constexpr Action nextAction(const RetryState& s, double now)
    {
        if (s.refused)
        {
            return Action::Wait;
        }
        if (s.rounds > 0 && !s.expired && now - s.last_round < ROUND_SPACING)
        {
            return Action::Wait;
        }
        if (s.rounds >= MAX_ROUNDS)
        {
            return Action::Refuse;
        }
        return s.rounds == 0 ? Action::Add : Action::Rewear;
    }

    constexpr void apply(RetryState& s, Action a, double now)
    {
        if (a == Action::Add || a == Action::Rewear)
        {
            ++s.rounds;
            s.last_round = now;
            s.expired = false;
        }
        else if (a == Action::Refuse)
        {
            s.refused = true;
        }
    }
}

#endif
