// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Standalone checks of llmeshretry.h (no viewer libraries):
//   g++ -std=c++20 -Wall -Wextra -Werror -I indra/newview indra/newview/tests/llmeshretry_test.cpp
// The status classifiers of the mesh repository (final answer, transient answer) and the retry rule (9 asks
// after the first, the wait doubling from 0.5 s to 64 s with 20 % jitter, none planned after 180 s) and the record of what was
// given up.  Transport errors are transient through
// HttpStatus::isRetryable(), which this standalone test does not link; the classifiers here cover HTTP codes.

#include "llmeshretry.h"

#include <cstdio>
#include <initializer_list>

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

    bool near(double a, double b)
    {
        return a > b - 1e-9 && a < b + 1e-9;
    }

    void check_code(int code)
    {
        const bool is_final = LLMeshRetry::isFinalHttpCode(code);
        const bool transient = LLMeshRetry::isTransientHttpCode(code);
        check(!(is_final && transient), "a code is never final and transient at once");
        if (code == 404 || code == 410)
        {
            check(is_final && !transient, "404 and 410 are final");
        }
        else if (code == 403 || code == 408 || code == 425 || code == 429)
        {
            check(!is_final && transient, "403, 408, 425 and 429 are transient");
        }
        else if (code >= 499 && code <= 599)
        {
            check(!is_final && transient, "499 and 5xx are transient");
        }
        else if (code >= 400 && code <= 498)
        {
            check(is_final && !transient, "any other 4xx is final");
        }
        else
        {
            check(!is_final && !transient, "a code outside 4xx and 5xx is neither");
        }
    }
}

int main()
{
    for (int code = 100; code <= 699; ++code)
    {
        check_code(code);
    }
    check(LLMeshRetry::isFinalHttpCode(400) && LLMeshRetry::isFinalHttpCode(401) && LLMeshRetry::isFinalHttpCode(416),
          "400, 401 and 416 are final");
    check(LLMeshRetry::isTransientHttpCode(500) && LLMeshRetry::isTransientHttpCode(503)
          && LLMeshRetry::isTransientHttpCode(499), "500, 503 and 499 are transient");

    // 9 asks after the first one: failures 1 to 9 are asked again, the 10th is given up
    check(!LLMeshRetry::mayReask(0), "no failure, no ask");
    for (unsigned n = 1; n <= 9; ++n)
    {
        check(LLMeshRetry::mayReask(n), "failures 1 to 9 ask again");
    }
    check(!LLMeshRetry::mayReask(10) && !LLMeshRetry::mayReask(100), "the 10th failure gives up");

    // the wait: 0.5 s, 1 s, 2 s ... 64 s, 64 s, 191.5 s in all
    double total = 0.0;
    double expected = 0.5;
    for (unsigned n = 1; LLMeshRetry::mayReask(n); ++n)
    {
        check(near(LLMeshRetry::reaskDelay(n, 0.5), expected), "the wait doubles from 0.5 s to 64 s");
        total += LLMeshRetry::reaskDelay(n, 0.5);
        expected = expected < 64.0 ? expected * 2.0 : 64.0;
    }
    check(near(total, 191.5), "191.5 s in all");
    check(near(LLMeshRetry::reaskDelay(9, 0.5), 64.0), "the last re-ask waits 64 s");
    check(near(LLMeshRetry::reaskDelay(1, 0.0), 0.4) && near(LLMeshRetry::reaskDelay(1, 1.0), 0.6), "+-20 % on the first");
    check(near(LLMeshRetry::reaskDelay(9, 0.0), 51.2) && near(LLMeshRetry::reaskDelay(9, 1.0), 76.8), "+-20 % on the last");

    // the limit by elapsed time: quick failures get all 9 re-asks even with every wait at its longest ...
    for (const double unit : { 0.0, 0.5, 1.0 })
    {
        double elapsed = 0.0;
        unsigned reasks = 0;
        while (LLMeshRetry::mayReask(reasks + 1, elapsed))
        {
            ++reasks;
            elapsed += LLMeshRetry::reaskDelay(reasks, unit);
        }
        check(reasks == 9, "the plain schedule is not cut short by the time limit");
    }
    // ... and stalled ones get no further ask planned once 180 s have passed
    check(LLMeshRetry::mayReask(1, 0.0) && LLMeshRetry::mayReask(2, 179.9), "below the limit");
    check(!LLMeshRetry::mayReask(2, 180.0) && !LLMeshRetry::mayReask(2, 1000.0), "the limit ends the chain");
    check(!LLMeshRetry::mayReask(10, 1.0), "the count still ends the chain");

    // the record of what was given up
    using namespace LLMeshRetry;
    check(!wantsNewAsk(0), "nothing given up, nothing to ask");
    check(gaveUpLod(0) == 1 && gaveUpLod(3) == 8 && (GAVE_UP_LODS & GAVE_UP_SKIN) == 0, "the LOD bits are their own");
    unsigned char record = noteGiveUp(0, gaveUpLod(2), true);
    record = noteGiveUp(record, GAVE_UP_SKIN, true);
    check(wantsNewAsk(record) && record == (gaveUpLod(2) | GAVE_UP_SKIN), "transient give-ups add up");
    record = noteGiveUp(record, gaveUpLod(2), false);
    check(record == GAVE_UP_SKIN, "a final failure forgets only its own request");
    check(noteGiveUp(0, gaveUpLod(1), false) == 0, "a final failure is never asked again");
    check(wantsNewAsk(GAVE_UP_HEADER) && !wantsNewAsk(GAVE_UP_PHYSICS_HEADER), "physics headers are no worn mesh");

    if (failures == 0)
    {
        std::printf("llmeshretry_test: all checks passed\n");
        return 0;
    }
    std::printf("llmeshretry_test: %d check(s) failed\n", failures);
    return 1;
}
