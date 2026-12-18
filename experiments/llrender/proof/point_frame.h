// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../core/frame_plan.h"
#include <array>

namespace point
{
// The declaration order intentionally differs from the execution order.
enum class Op : std::size_t { readAll, readDepth, resolve, raster, prepare };

inline render::Plan select(const std::string& output)
{
    using namespace render;
    const std::array imports{
        Version{"vertices", Write::buffer}, Version{"indices", Write::buffer},
        Version{"pageIDs", Write::buffer}, Version{"table", Write::buffer},
        Version{"receivers", Write::buffer}
    };
    const std::array passes{
        Pass{"readAll", {{"visibility", Access::copyBuffer}, {"commands", Access::copyBuffer},
                         {"pool", Access::copyTexture}}, {}},
        Pass{"readDepth", {{"pool", Access::copyTexture}}, {}},
        Pass{"resolve", {{"pool", Access::sample}, {"table", Access::storage},
                         {"receivers", Access::storage}}, {{"visibility", Write::storageBuffer}}},
        Pass{"raster", {{"commands", Access::indirect}, {"vertices", Access::vertex},
                        {"indices", Access::index}, {"pageIDs", Access::vertex}},
                       {{"pool", Write::depth}}},
        Pass{"prepare", {{"vertices", Access::storage}}, {{"commands", Write::storageBuffer}}}
    };
    static_assert(passes.size() == static_cast<std::size_t>(Op::prepare) + 1);
    return compile(passes, imports, std::array{output});
}
} // namespace point
