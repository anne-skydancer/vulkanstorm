// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include "point_frame.h"

namespace point
{
struct CommandStep
{
    Op op;
    GLbitfield before;
};

inline GLbitfield visibility(render::Access a)
{
    using render::Access;
    switch (a)
    {
        case Access::indirect: return GL_COMMAND_BARRIER_BIT;
        case Access::vertex: return GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT;
        case Access::index: return GL_ELEMENT_ARRAY_BARRIER_BIT;
        case Access::storage: return GL_SHADER_STORAGE_BARRIER_BIT;
        case Access::sample: return GL_TEXTURE_FETCH_BARRIER_BIT;
        case Access::image: return GL_SHADER_IMAGE_ACCESS_BARRIER_BIT;
        case Access::copyBuffer: return GL_BUFFER_UPDATE_BARRIER_BIT;
        case Access::copyTexture: return GL_TEXTURE_UPDATE_BARRIER_BIT;
    }
    throw std::invalid_argument("unsupported GL consumer");
}

inline std::vector<CommandStep> lower(const render::Plan& plan)
{
    std::vector<CommandStep> result;
    for (const auto& step : plan)
    {
        GLbitfield bits = 0;
        for (const auto& edge : step.edges)
            if (edge.writer == render::Write::storageBuffer || edge.writer == render::Write::storageImage)
                bits |= visibility(edge.consumer);
        result.push_back({static_cast<Op>(step.pass), bits});
    }
    return result;
}
} // namespace point
