// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Standalone checks of lloutfitcheck.h (no viewer libraries):
//   g++ -std=c++20 -Wall -Wextra -Werror -I indra/newview indra/newview/tests/lloutfitcheck_test.cpp
// Part A: the phantom test (host and start-time combinations, including A to B to A).
// Part C: the quiet window, and the round limits and the refusal, with a fake clock.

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

        // an expired request counts as a failed round: the next round does not wait
        RetryState e;
        apply(e, Action::Add, 0.0);
        e.expired = true;
        check(nextAction(e, 1.0) == Action::Rewear, "an expired round is followed at once by the next");
        apply(e, Action::Rewear, 1.0);
        check(!e.expired && nextAction(e, 2.0) == Action::Wait, "the flag is consumed by the next round");
        e.expired = true;
        apply(e, Action::Rewear, 2.0);
        e.expired = true;
        check(nextAction(e, 3.0) == Action::Refuse, "an expired 3rd round is refused at once");
    }
}

int main()
{
    phantom_rules();
    quiet_window();
    rounds_and_refusal();
    if (failures == 0)
    {
        std::printf("lloutfitcheck_test: all checks passed\n");
        return 0;
    }
    std::printf("lloutfitcheck_test: %d check(s) failed\n", failures);
    return 1;
}
