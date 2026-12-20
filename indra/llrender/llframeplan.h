// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace llframe
{
// Per-view values only. No graphics handles, viewer pointers or mutable
// process state. A probe can run inside a world draw without replacing its
// caller's plan. A suppressed scene still clears and resolves the surface.
enum class View { Display, Snapshot, Probe };

struct Plan
{
    View view;
    bool wireframe;
    bool draw;
    bool prepass;
    bool deferred;

    template<class Commands>
    void execute(Commands& commands) const
    {
        commands.begin(wireframe);
        if (draw)
        {
            if (prepass && view != View::Probe)
                commands.depth();
            commands.geometry(view);
        }
        // Remove shader inputs before they become the next pass's outputs.
        // Probe rendering manages its texture state inside the probe path.
        if (view != View::Probe)
            commands.unbind();
        commands.end();
        if (deferred)
            commands.light();
    }
};
}
