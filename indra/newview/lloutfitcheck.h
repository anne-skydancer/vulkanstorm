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
    constexpr double GATE_LIMIT = 30.0;             // a held teleport asks the user after this long (forced teleport)
    constexpr double GATE_LIMIT_USER = 10.0;        // the same for a teleport the user asked for
    constexpr double PENDING_LINK_STALE = 5.0;      // a COF link request older than this counts as done for the gate

    // ---- When did the region change begin? ----
    // The commit rule: the start time of a teleport counts as "the region changed" only when the agent really
    // moves into another region (LLAgent::setRegion with an old region), not when a teleport merely finishes.
    // A local teleport, a failed or a cancelled teleport never commits.
    enum class TpPhase { Idle, Start, Requested, Moving, Other };

    constexpr bool tpInFlight(TpPhase p)
    {
        return p == TpPhase::Start || p == TpPhase::Requested || p == TpPhase::Moving;
    }

    // Is the teleport start time stamped when the state changes from prev to next?  START stamps; REQUESTED
    // or MOVING stamp when no START (or later phase) of this teleport was seen ("finish without start").
    constexpr bool stampsTeleportStart(TpPhase prev, TpPhase next)
    {
        if (next == TpPhase::Start)
        {
            return prev != TpPhase::Start;
        }
        if (next == TpPhase::Requested || next == TpPhase::Moving)
        {
            return !tpInFlight(prev);
        }
        return false;
    }

    // The agent moves from one region into another while the teleport state is "phase": the new committed
    // time of the region change.
    constexpr double commitRegionChange(double committed, double teleport_start, TpPhase phase)
    {
        return (tpInFlight(phase) && teleport_start > committed) ? teleport_start : committed;
    }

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
        bool   refused = false;
    };

    // What to do next for an item that is still missing.
    constexpr Action nextAction(const RetryState& s, double now)
    {
        if (s.refused)
        {
            return Action::Wait;
        }
        if (s.rounds > 0 && now - s.last_round < ROUND_SPACING)
        {
            return Action::Wait;
        }
        if (s.rounds >= MAX_ROUNDS)
        {
            return Action::Refuse;
        }
        return s.rounds == 0 ? Action::Add : Action::Rewear;
    }

    // What a round does.  Every round asks again (ADD); a round that takes the item off first (round 2 and 3)
    // does so only when a local object exists, and by item, so it never removes the COF link.  An item with no
    // local object gets another ADD.
    struct RoundPlan
    {
        bool add;
        bool detach;
        bool removes_cof_link;
    };

    constexpr RoundPlan planRound(Action a, bool has_local_object)
    {
        return RoundPlan{ a == Action::Add || a == Action::Rewear,
                          a == Action::Rewear && has_local_object,
                          false };
    }

    constexpr void apply(RetryState& s, Action a, double now)
    {
        if (a == Action::Add || a == Action::Rewear)
        {
            ++s.rounds;
            s.last_round = now;
        }
        else if (a == Action::Refuse)
        {
            s.refused = true;
        }
    }
}

#endif
