// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// The pure rules of attachment identity and teleport readiness, with no viewer libraries, so that a
// standalone test can check them, see indra/newview/tests/lloutfitcheck_test.cpp.
//
// Owner requirement (2026-11-28): own attachments get rezzed with the own avatar and are not lost along the way.
//
//  - A "phantom" is an attachment object the viewer still holds in its list of worn attachments although the
//    region the avatar is in does not have it on the avatar (a leftover of an earlier region).  An object is
//    really worn only if the current region announced it (sent an object update for it) after the last
//    region change began.  The start time rules out a return to the region that created the phantom (A to B
//    to A); the host rules out late updates from the old region.

#ifndef LL_LLOUTFITCHECK_H
#define LL_LLOUTFITCHECK_H

namespace LLOutfitCheck
{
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

    // Does a "teleport finished" signal (a first parcel update) count as an arrival, so that it consumes the
    // region-change flag and arms the outfit check?  Not while the teleport is in START, REQUESTED or MOVING: a
    // late first parcel update of the login would otherwise consume the flag of the teleport that follows it.
    // From START_ARRIVAL on the new region is set (the flag is set), so the update counts.
    constexpr bool finishIsArrival(TpPhase p)
    {
        return !tpInFlight(p);
    }

    // The flag "the agent moved into a region since the last arrival" and when it delivers the arrival notice.
    struct ArrivalFlag
    {
        bool changed = false;

        // LLAgent::setRegion: the first region of the session (login), or a move out of an old region while a
        // teleport is in flight.  A region crossing does not set it.
        void onSetRegion(bool had_region, TpPhase p)
        {
            if (!had_region || tpInFlight(p))
            {
                changed = true;
            }
        }

        // A teleport-finished signal in state p.  Returns false: the signal is not an arrival, nothing changes.
        // Returns true: arrival; region_changed tells whether the region changed, and the flag is consumed.
        bool onFinish(TpPhase p, bool& region_changed)
        {
            if (!finishIsArrival(p))
            {
                return false;
            }
            region_changed = changed;
            changed = false;
            return true;
        }

        // A teleport failed or was cancelled and the state is p now: a finish skipped during that flight is
        // never replayed, so it is delivered here once.  Never while another teleport is in flight.
        bool onTeleportEnd(TpPhase p)
        {
            if (changed && finishIsArrival(p))
            {
                changed = false;
                return true;
            }
            return false;
        }
    };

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

    // The user takes off an object the current region did not announce (a phantom): the sim may have nothing to
    // kill.  The local object is dropped, so the item leaves the avatar and the COF at once, unless a restriction
    // blocks the detach, or the region announced the object meanwhile (then the sim kills it).  It is dropped only
    // if the detach by item was sent, or the item is gone from the inventory (nothing can be sent for it).  An
    // item that is known but not sent (e.g. its object waits in the pending list) is kept: the sim may have it.
    constexpr bool dropPhantomLocally(bool announced_by_current_region, bool detach_blocked,
                                      bool detach_sent, bool item_known)
    {
        return !announced_by_current_region && !detach_blocked && (detach_sent || !item_known);
    }

}

#endif
