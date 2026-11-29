// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Standalone checks of lloutfitcheck.h (no viewer libraries):
//   g++ -std=c++20 -Wall -Wextra -Werror -I indra/newview indra/newview/tests/lloutfitcheck_test.cpp
// Part A: the phantom test (host and start-time combinations, including A to B to A).
// Part C: the quiet window, and the round limits and the refusal, with a fake clock.
// Also: when the start of a region change is committed, which teleport finish arms, what keeps a COF link when an
// object goes, and when a phantom is dropped locally.

#include "lloutfitcheck.h"

#include <cstdio>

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

    using namespace LLOutfitCheck;

    void phantom_rules()
    {
        // login in region A (start 0), the object was announced by A at t=5
        check(isReallyWorn(true, true, 5.0, 0.0), "announced by the current region after login: worn");
        // teleport A -> B starts at t=100; B announces the object at t=103
        check(isReallyWorn(true, true, 103.0, 100.0), "announced by B after the teleport began: worn");
        // B never announces it: last update came from A at t=90, the host is not the current one
        check(!isReallyWorn(true, false, 90.0, 100.0), "last update from the old region: phantom");
        // right host but the stamp is older than the teleport
        check(!isReallyWorn(true, true, 90.0, 100.0), "right host but before the teleport began: phantom");
        // A -> B -> A: back in A (current host), the object still carries A's old stamp from t=90
        check(!isReallyWorn(true, true, 90.0, 200.0), "return to the first region without a new update: phantom");
        // after the return A announces it again at t=205
        check(isReallyWorn(true, true, 205.0, 200.0), "return to the first region and announced again: worn");
        // not in the list at all
        check(!isReallyWorn(false, true, 205.0, 200.0), "not in the list: not worn");
        // update at the very start time counts
        check(isReallyWorn(true, true, 100.0, 100.0), "update at the start time counts");
    }

    void quiet_window()
    {
        check(!quietWindowOpen(3.0, 0.0, 0.0), "too early after the arrival");
        check(!quietWindowOpen(6.0, 0.0, 5.0), "an attachment arrived 1 s ago");
        check(quietWindowOpen(7.5, 0.0, 5.0), "5 s after the arrival and 2 s of quiet");
        check(!quietWindowOpen(14.0, 0.0, 13.5), "busy but not yet at the latest time");
        check(quietWindowOpen(15.0, 0.0, 14.9), "never later than 15 s after the arrival");
    }

    void rounds_and_refusal()
    {
        RetryState s;
        double now = 1000.0;
        check(nextAction(s, now) == Action::Add, "round 1 is ADD");
        apply(s, Action::Add, now);
        check(s.rounds == 1, "one round counted");
        check(nextAction(s, now + 9.9) == Action::Wait, "rounds are 10 s apart");
        now += 10.0;
        check(nextAction(s, now) == Action::Rewear, "round 2 takes off and wears again");
        apply(s, Action::Rewear, now);
        now += 10.0;
        check(nextAction(s, now) == Action::Rewear, "round 3 takes off and wears again");
        apply(s, Action::Rewear, now);
        check(s.rounds == MAX_ROUNDS, "three rounds");
        check(nextAction(s, now + 5.0) == Action::Wait, "wait after the last round");
        now += 10.0;
        check(nextAction(s, now) == Action::Refuse, "still missing after 3 rounds: refused");
        apply(s, Action::Refuse, now);
        check(s.refused && s.rounds == MAX_ROUNDS, "refused, no 4th round");
        check(nextAction(s, now + 1000.0) == Action::Wait, "no retry until the next arrival");

        // a counter reset per arrival is a fresh state
        RetryState fresh;
        check(nextAction(fresh, now) == Action::Add, "a new arrival starts again at round 1");
    }

    // A fake LLAgent: the teleport start time and the committed region change time, driven like LLAgent does
    struct FakeAgent
    {
        TpPhase phase = TpPhase::Idle;
        double teleport_start = 0.0;
        double committed = 0.0;
        void setState(TpPhase next, double now)
        {
            if (stampsTeleportStart(phase, next))
            {
                teleport_start = now;
            }
            phase = next;
        }
        void setRegionFromOldRegion()   // the agent moves from one region into another
        {
            committed = commitRegionChange(committed, teleport_start, phase);
        }
    };

    void region_change_commit()
    {
        // START, fail, local finish: nothing is committed (a local finish never reaches setRegion)
        FakeAgent a;
        a.setState(TpPhase::Start, 100.0);
        a.setState(TpPhase::Idle, 103.0);   // failed
        check(a.committed == 0.0, "START, fail, local finish: nothing committed");
        // a later real teleport commits its own start, not the stale one
        a.setState(TpPhase::Start, 200.0);
        a.setState(TpPhase::Requested, 201.0);
        check(a.teleport_start == 200.0, "REQUESTED after START does not stamp again");
        a.setState(TpPhase::Moving, 205.0);
        a.setRegionFromOldRegion();
        check(a.committed == 200.0, "START, region switch: the start time is committed");
        a.setState(TpPhase::Other, 206.0);
        a.setState(TpPhase::Idle, 210.0);
        // a local teleport after that: no state change into START, and no region switch
        check(a.committed == 200.0, "a local teleport leaves the committed time");
        // a region crossing (no teleport under way) never commits
        a.teleport_start = 300.0;
        a.setRegionFromOldRegion();
        check(a.committed == 200.0, "a region crossing does not commit");

        // finish without start: NONE goes straight to REQUESTED
        FakeAgent b;
        b.setState(TpPhase::Start, 50.0);
        b.setState(TpPhase::Idle, 52.0);    // failed, the stale start stays
        b.setState(TpPhase::Requested, 400.0);
        check(b.teleport_start == 400.0, "finish without start: stamped at REQUESTED");
        b.setState(TpPhase::Moving, 401.0);
        b.setRegionFromOldRegion();
        check(b.committed == 400.0, "finish without start: committed at the region switch");

        // from a held (PENDING, same as Idle here) teleport to MOVING with no REQUESTED
        FakeAgent c;
        c.setState(TpPhase::Moving, 500.0);
        c.setRegionFromOldRegion();
        check(c.committed == 500.0, "straight to MOVING: stamped and committed");

        // a stale start older than the committed time is not committed again
        FakeAgent d;
        d.committed = 600.0;
        d.teleport_start = 590.0;
        d.phase = TpPhase::Moving;
        d.setRegionFromOldRegion();
        check(d.committed == 600.0, "an older start never lowers the committed time");
    }

    void round_plan()
    {
        // round 1 asks again and takes nothing off
        check(planRound(Action::Add, true).add && !planRound(Action::Add, true).detach, "round 1: ADD only");
        // round 2 or 3 with a local object: ADD and take it off by item
        check(planRound(Action::Rewear, true).add && planRound(Action::Rewear, true).detach,
              "round 2: ADD and detach by item when a local object exists");
        // round 2 or 3 without a local object: another ADD, nothing taken off
        check(planRound(Action::Rewear, false).add && !planRound(Action::Rewear, false).detach,
              "round 2 without a local object: ADD only");
        check(!planRound(Action::Wait, true).add && !planRound(Action::Refuse, true).detach, "wait and refuse do nothing");
        check(MAX_ROUNDS == 3 && GATE_LIMIT_USER < GATE_LIMIT, "limits");
    }

    void arrival_finish()
    {
        // The first parcel update of the login: no teleport under way
        check(finishIsArrival(TpPhase::Idle), "finish with no teleport (login, local, after arrival): consumes");
        // A late login update while a teleport is under way must leave the flag for the real arrival
        check(!finishIsArrival(TpPhase::Start), "finish in START: not the arrival");
        check(!finishIsArrival(TpPhase::Requested), "finish in REQUESTED: not the arrival");
        check(!finishIsArrival(TpPhase::Moving), "finish in MOVING: not the arrival");
        check(!finishIsArrival(TpPhase::StartArrival), "finish in START_ARRIVAL: not yet the arrival");
        // ARRIVING, LOCAL and the like map to Other
        check(finishIsArrival(TpPhase::Other), "finish in ARRIVING: the arrival");
        // START_ARRIVAL does not change what stamps or commits
        check(!stampsTeleportStart(TpPhase::StartArrival, TpPhase::Other), "START_ARRIVAL to ARRIVING stamps nothing");
        check(stampsTeleportStart(TpPhase::StartArrival, TpPhase::Start), "a new teleport after START_ARRIVAL stamps");
        check(commitRegionChange(5.0, 9.0, TpPhase::StartArrival) == 5.0, "START_ARRIVAL never commits");
    }

    void cof_link_rules()
    {
        // a rewear detach (mark live): the link stays
        check(keepCofLink(rewearMarkLive(true, 110.0, 100.0), false), "rewear detach keeps the COF link");
        // the user takes the item off: the mark was cleared, the link goes
        check(!keepCofLink(rewearMarkLive(false, 110.0, 100.0), false), "user detach removes the COF link");
        // a mark older than its lifetime no longer protects the link
        check(!rewearMarkLive(true, 100.0 + REWEAR_MARK_LIFETIME, 100.0), "a stale rewear mark expires");
        check(rewearMarkLive(true, 100.0 + REWEAR_MARK_LIFETIME - 0.5, 100.0), "a fresh rewear mark holds");
        // another object of the item is worn (a phantom replaced by the real one): the link stays
        check(keepCofLink(false, true), "another worn object keeps the COF link");
        check(!keepCofLink(false, false), "nothing keeps the COF link");
    }

    void phantom_drop()
    {
        check(dropPhantomLocally(false, false), "a phantom the user takes off is dropped locally");
        check(!dropPhantomLocally(true, false), "an announced object is killed by the sim, not dropped");
        check(!dropPhantomLocally(false, true), "a blocked detach drops nothing");
        check(!dropPhantomLocally(true, true), "announced and blocked drops nothing");
    }
}

int main()
{
    phantom_rules();
    quiet_window();
    rounds_and_refusal();
    region_change_commit();
    round_plan();
    arrival_finish();
    cof_link_rules();
    phantom_drop();
    if (failures == 0)
    {
        std::printf("lloutfitcheck_test: all checks passed\n");
        return 0;
    }
    std::printf("lloutfitcheck_test: %d check(s) failed\n", failures);
    return 1;
}
