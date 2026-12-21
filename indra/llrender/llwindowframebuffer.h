// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace llrender
{
// The display context alone owns a composition target. A worker or a
// platform without a display device always sees the native framebuffer.
inline thread_local unsigned int windowFramebuffer = 0;
}
