/**
 * @file llstochasticreprojection_test.cpp
 * @brief Standalone checks of llstochasticreprojection.h (glm only):
 *   g++ -std=c++20 -O2 -Wall -Wextra -Werror -I indra/newview indra/newview/tests/llstochasticreprojection_test.cpp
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

// A pixel's place on the last frame's screen, at the heights where people build: a view that stands
// still reads its own pixel, and a view that moves reads where the surface was.

#include "llstochasticreprojection.h"

#include "glm/geometric.hpp"
#include "glm/gtc/matrix_transform.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

namespace
{
    constexpr float WIDTH = 2560.f;
    constexpr float HEIGHT = 1440.f;
    int failures = 0;

    void check(bool ok, const char* what, float height, double px)
    {
        if (!ok)
        {
            ++failures;
            std::printf("FAILED: %s at %.0f m: %.4f px\n", what, height, px);
        }
    }

    // where clip-space `clip` lands on the screen, in pixels
    glm::dvec2 pixel(const glm::dvec4& clip)
    {
        return glm::dvec2(clip.x / clip.w * 0.5 + 0.5, clip.y / clip.w * 0.5 + 0.5) * glm::dvec2(WIDTH, HEIGHT);
    }

    glm::mat4 view(const glm::vec3& eye, float yaw, float pitch)
    {
        const glm::vec3 at(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch));
        return glm::lookAt(eye, eye + at, glm::vec3(0.f, 0.f, 1.f));
    }

    struct Worst
    {
        double mRule = 0.0;     // LLStochasticEngine::reprojection
        double mSingle = 0.0;   // the same product in single precision
    };

    // the farthest any pixel of 2000 random views is read from its place on the last frame's screen
    Worst worst(float height, const glm::vec3& step, float turn)
    {
        const glm::mat4 proj = glm::perspective(1.f, WIDTH / HEIGHT, 0.1f, 256.f);
        std::mt19937 gen(1);
        std::uniform_real_distribution<float> unit(0.f, 1.f);
        Worst result;
        for (int i = 0; i < 2000; ++i)
        {
            const glm::vec3 eye(unit(gen) * 256.f, unit(gen) * 256.f, height + unit(gen) * 5.f);
            const float yaw = unit(gen) * 6.283f;
            const float pitch = (unit(gen) - 0.5f) * 1.6f;
            const glm::mat4 last = view(eye, yaw, pitch);
            const glm::mat4 now = view(eye + step, yaw + turn, pitch);

            // a surface 1 to 5 m away, through the two cameras as the frames were drawn
            const float depth = 1.f + unit(gen) * 4.f;
            const glm::dvec4 eye_pos((unit(gen) - 0.5f) * depth, (unit(gen) - 0.5f) * depth, -depth, 1.0);
            const glm::dvec4 world = glm::inverse(glm::dmat4(now)) * eye_pos;
            const glm::dvec4 clip = glm::dmat4(proj) * eye_pos;
            const glm::dvec2 truth = pixel(glm::dmat4(proj) * glm::dmat4(last) * world);

            const glm::vec4 ndc(clip / clip.w);   // what the shader has
            const glm::mat4 rule = LLStochasticEngine::reprojection(proj, last, proj, now);
            const glm::mat4 single = proj * last * glm::inverse(proj * now);
            result.mRule = std::max(result.mRule, glm::length(pixel(glm::dvec4(rule * ndc)) - truth));
            result.mSingle = std::max(result.mSingle, glm::length(pixel(glm::dvec4(single * ndc)) - truth));
        }
        return result;
    }
}

int main()
{
    for (float height : { 25.f, 1500.f, 3580.f, 3950.f })
    {
        const Worst still = worst(height, glm::vec3(0.f), 0.f);
        const Worst moving = worst(height, glm::vec3(0.003f, 0.003f, 0.0026f), 0.0009f);
        std::printf("%5.0f m, worst px: still %.4f (single precision %.1f), moving %.4f (%.1f)\n",
                    height, still.mRule, still.mSingle, moving.mRule, moving.mSingle);
        // 1/64 px: below it the history is read as one whole texel (stoch_history_catmull_rom)
        check(still.mRule < 1.0 / 64.0, "a still view reads another place", height, still.mRule);
        check(moving.mRule < 1.0 / 64.0, "a moving view reads another place", height, moving.mRule);
        // the case is one that single precision gets wrong, or the checks above say nothing
        check(height < 1000.f || still.mSingle > 1.0, "single precision passes too", height, still.mSingle);
    }
    if (failures == 0)
    {
        std::printf("llstochasticreprojection_test: all checks passed\n");
    }
    return failures == 0 ? 0 : 1;
}
