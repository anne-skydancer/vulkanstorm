// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The display owner installs its composition target here. Zero keeps the
// platform default, including on GL upload threads with shared contexts.
namespace llrender
{
inline thread_local unsigned int windowFramebuffer = 0;
}
