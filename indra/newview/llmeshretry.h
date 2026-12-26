// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// The retry rule of the mesh repository, one for every mesh request (header, LOD, skin, physics shape and
// decomposition), and the record of what was given up.  Pure functions only (no viewer libraries), so that a
// standalone test can check them, see indra/newview/tests/llmeshretry_test.cpp.
//
// Rule (owner, 2026-12-25; three minutes instead of two since 2026-12-26, for crowds of 70 and more): an ask that
// fails with a transient failure is asked again up to 9 times, the wait doubling from 0.5 s to 64 s and then 64 s
// once more (191.5 s of waiting in all; the first 8 are the schedule of Firestorm's RequestStats), each wait
// +-20 %; the time the asks themselves take comes on top.  This is the only retry: llcorehttp is told not to
// retry the mesh GETs.  A failure that comes 180 s or more after the first one plans no further ask, so that stalled
// transfers cannot stretch the chain; an ask planned before that may still go out later.  Then the ask is given up with one warning in the log (no notice on screen).
// A worn mesh (header, LOD, skin) given up that way is asked for again when the wanted LOD of a worn object goes
// up, when the camera is focused on the wearer, after a teleport, when the item is worn again, from Reset Mesh LOD,
// and when one of the mesh and its skin arrives after the other was given up (owner, 2026-12-26).  Physics shapes and
// decompositions stay given up for the session.  A final failure is not asked again, except that
// Reset Mesh LOD asks for a worn mesh's skin whatever the failure was (LLVOVolume::skinFailed).

#ifndef LL_LLMESHRETRY_H
#define LL_LLMESHRETRY_H

namespace LLMeshRetry
{
    constexpr unsigned MAX_REASKS = 9;          // asks after the first one
    constexpr double FIRST_REASK_SECONDS = 0.5; // doubles with every further ask ...
    constexpr double MAX_REASK_SECONDS = 64.0;  // ... up to this
    constexpr double REASK_JITTER = 0.2;        // +-20 % of the wait
    constexpr double REASK_LIMIT_SECONDS = 180.0; // no re-ask is planned this long after the first failure

    // The HTTP answers that are final: the simulator has no (usable) data and will not have it a moment later.
    // 404 (not found), 410 (gone), and any other 4xx that is not in the transient list below.
    constexpr bool isFinalHttpCode(int code)
    {
        return code >= 400 && code <= 498 && code != 403 && code != 408 && code != 425 && code != 429;
    }

    // The HTTP answers that may pass: 403, 408 (timeout), 425 (too early), 429 (too many requests), and the
    // 499..599 that HttpStatus::isRetryable() lists (5xx and the special 499).
    constexpr bool isTransientHttpCode(int code)
    {
        return code == 403 || code == 408 || code == 425 || code == 429 || (code >= 499 && code <= 599);
    }

    // failures: the consecutive failures of the ask so far, this one included (the first failure is 1)
    constexpr bool mayReask(unsigned failures)
    {
        return failures >= 1 && failures <= MAX_REASKS;
    }

    // The same, with the time since the first of these failures (0 for the first one)
    constexpr bool mayReask(unsigned failures, double seconds_since_first)
    {
        return mayReask(failures) && seconds_since_first < REASK_LIMIT_SECONDS;
    }

    // The wait before the ask that follows failure number 'failures' (1 .. MAX_REASKS); unit: a random number
    // in [0, 1]
    constexpr double reaskDelay(unsigned failures, double unit)
    {
        const double wait = FIRST_REASK_SECONDS * static_cast<double>(1u << (failures - 1));
        return (wait < MAX_REASK_SECONDS ? wait : MAX_REASK_SECONDS) * (1.0 + REASK_JITTER * (2.0 * unit - 1.0));
    }

    // What of a mesh was given up after transient failures, as bits
    constexpr unsigned char GAVE_UP_LODS = 0x0f;            // bit 0 .. 3: the LOD of that number
    constexpr unsigned char GAVE_UP_SKIN = 0x10;
    constexpr unsigned char GAVE_UP_HEADER = 0x20;          // the header a LOD wish waits for
    constexpr unsigned char GAVE_UP_PHYSICS_HEADER = 0x40;  // the header a physics shape or decomposition waits for

    constexpr unsigned char gaveUpLod(int lod)
    {
        return static_cast<unsigned char>(1u << lod);
    }

    // The record after the request for 'what' ended: a transient give-up is remembered, a final one is forgotten
    // so that nothing asks for it again
    constexpr unsigned char noteGiveUp(unsigned char record, unsigned char what, bool transient)
    {
        return static_cast<unsigned char>(transient ? (record | what) : (record & ~what));
    }

    // true if a trigger has something to ask again for (worn meshes only: physics headers are not)
    constexpr bool wantsNewAsk(unsigned char record)
    {
        return (record & (GAVE_UP_LODS | GAVE_UP_SKIN | GAVE_UP_HEADER)) != 0;
    }
}

#endif // LL_LLMESHRETRY_H
