// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace llproxy
{
    // Display-thread-only opt-in for the isolated direct-launch binary.
    bool enabled();
    void restore();
}
