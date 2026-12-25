// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llpointshadowgrid.h"

// The lookup has one matrix for the whole projector. A side that retains a
// different pose would be omitted by setupLight and sample as fully lit.
// Work on the actual records: a rectangular beam may require only 0,3,4.
namespace llprojectorgroup
{
struct Stats
{
    unsigned active = 0, deferred = 0, partial = 0, repairs = 0, incomplete = 0;
};

template<class Records, class Draw>
Stats finish(Records& records, Draw draw)
{
    using llprojectorpool::poseChanged;
    Stats stats;
    using Tile = typename Records::mapped_type;
    for (auto it = records.begin(); it != records.end(); )
    {
        const auto first = it;
        const auto& head = first->second;
        if (head.grid.gu != 5 || head.grid.gv != 1)
        {
            ++it;
            continue;
        }
        // Match setupLight's reference choice, including the first-on-tie rule.
        const Tile* newest = nullptr;
        do
        {
            const auto& t = it->second;
            if (llpointgrid::ready(t) && (!newest || t.drawnFrame > newest->drawnFrame))
                newest = &t;
            ++it;
        }
        while (it != records.end() && it->second.lamp == head.lamp);

        // Leave admission of a completely cold lamp with the existing budget.
        // Once one face is available, all of its siblings need the same pose.
        if (!newest)
        {
            ++stats.deferred;
            continue;
        }
        ++stats.active;
        const auto reference = newest->drawnPose;
        const bool updating = poseChanged(reference,head.curPose);
        bool partial = false, incomplete = false;
        for (auto face = first; face != it; ++face)
        {
            auto& t = face->second;
            const bool ready = llpointgrid::ready(t);
            const bool compatible = ready && !poseChanged(reference,t.drawnPose);
            partial |= !compatible;
            // Pose tolerance is not transitive. Two faces can each be close
            // to the current pose but too far from each other for publication.
            if (ready && !poseChanged(t.drawnPose,head.curPose) && (compatible || updating))
                continue;
            if (t.placed && t.volumeValid)
            {
                draw(t);
                ++stats.repairs;
            }
            incomplete |= !llpointgrid::ready(t) || poseChanged(t.drawnPose,head.curPose);
        }
        stats.partial += partial;
        stats.incomplete += incomplete;
    }
    return stats;
}
} // namespace llprojectorgroup
