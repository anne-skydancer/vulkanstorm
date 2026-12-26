/**
 * @file llstochasticreprojection.h
 * @brief Where a surface of this frame was on the last frame's screen
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Vulkanstorm Viewer Source Code
 * Copyright (C) 2026, Anne Skydancer
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, version 3 of the License or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See LICENSE and
 * NOTICE.md in the source tree.
 */

#ifndef LL_LLSTOCHASTICREPROJECTION_H
#define LL_LLSTOCHASTICREPROJECTION_H

// Header-only and free of GL and viewer types: indra/newview/tests/llstochasticreprojection_test.cpp
// checks it standalone.

#include "glm/mat4x4.hpp"
#include "glm/matrix.hpp"

namespace LLStochasticEngine
{
    // This frame's clip space to the last frame's: the world position of the surface, through the
    // last frame's camera. In double precision: the world's origin is the region's, so a camera high
    // up has a large translation, and the inverse of its matrix in single precision puts a still view
    // off by pixels (at 3580 m 1.5 in the median view and 9 in the worst). The product itself is close to the identity and
    // fits a float matrix.
    inline glm::mat4 reprojection(const glm::mat4& last_projection, const glm::mat4& last_modelview,
                                  const glm::mat4& projection, const glm::mat4& modelview)
    {
        return glm::mat4(glm::dmat4(last_projection) * glm::dmat4(last_modelview) *
                         glm::inverse(glm::dmat4(projection) * glm::dmat4(modelview)));
    }
}

#endif // LL_LLSTOCHASTICREPROJECTION_H
