// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace llproxy
{
    // Display-thread shader admission is separate from atlas and caster allocation.
    bool shadersReady();
    bool packetsReady();
    bool transmissionReady();
    bool enabled();
    void restore();
}
