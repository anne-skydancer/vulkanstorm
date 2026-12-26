// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// First presentation only. The wearer owns the one-way visible latch, so
// neither a later LOD transition nor a new outfit can hide a visible avatar.
namespace llfirstmesh
{
struct Budget
{
    unsigned frame = 0;
    unsigned issued = 0;

    bool take(unsigned now)
    {
        if (frame != now)
        {
            frame = now;
            issued = 0;
        }
        if (issued >= 32) return false;
        ++issued;
        return true;
    }
};

struct Scan
{
    unsigned meshes = 0;
    unsigned waiting = 0;
    unsigned lower = 0;
    unsigned requests = 0;
    unsigned failed = 0;
    unsigned asked = 0; // waiting meshes whose request is still running or due to be asked again
    unsigned levels[4] = {};

    // A real, finer resident mesh also suffices when the camera recedes.
    // The target has already been resolved against the asset's LOD table.
    void check(int target, int resident, bool geometry, bool skin)
    {
        ++meshes;
        if (target < 0 || target > 3)
        {
            ++waiting;
            return;
        }
        ++levels[target];
        if (geometry && resident < target) ++lower;
        if (!geometry || !skin || resident < target) ++waiting;
    }

    bool promote(int current, int requested, Budget& budget, unsigned frame)
    {
        if (current == requested || requested < 0 || requested > 3 ||
            requests >= 8 || !budget.take(frame)) return false;
        ++requests;
        return true;
    }
};

struct Gate
{
    Scan last;
    // A wearer who is out of view, or still loading for another reason, is not checked and asks for nothing. Only this
    // much of a longer pause counts as waiting, or one who comes back into view would leave the cloud at the first check, before the wanted detail is asked for.
    static constexpr double LONGEST_STEP = 5.;
    double start = -1.; // moved on by what each pause between checks has over LONGEST_STEP
    double checked = -1.;
    unsigned promotions = 0;
    unsigned lowerScans = 0;
    bool expired = false;

    bool pending(const Scan& scan, double now, double limit)
    {
        last = scan;
        promotions += scan.requests;
        if (scan.lower) ++lowerScans;
        if (start >= 0. && now - checked > LONGEST_STEP) start += now - checked - LONGEST_STEP;
        checked = now;
        if (scan.waiting && start < 0.) start = now;
        // Never reset this deadline on a mesh notification. It does not
        // apply while a request is on the retry schedule (llmeshretry.h),
        // which ends by itself (owner, 2026-12-25). A piece that waits for
        // anything else must not strand the wearer in the loading state.
        expired = scan.waiting && !scan.asked && now - start >= limit;
        return scan.waiting && !expired;
    }
};
}
