// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <glm/glm.hpp>

namespace llshadowview
{
struct Lookup
{
    glm::mat4 fromEye;
    glm::vec3 originEye;
};

// Both matrices are affine. Keep the actual render view, including off-axis
// and reflected views. Cancel the two large translations before converting
// the small eye-space displacement to float or applying a perspective divide.
inline Lookup relative(const glm::mat4& camera, const glm::mat4& lampToWorld)
{
    const glm::dmat3 basis(camera);
    const glm::dvec3 centre = basis * glm::dvec3(lampToWorld[3]) + glm::dvec3(camera[3]);
    const glm::dmat3 axes = glm::inverse(basis * glm::dmat3(lampToWorld));
    glm::mat4 local{glm::mat3(axes)};
    local[3] = glm::vec4(glm::vec3(-(axes * centre)), 1.0f);
    return {local, glm::vec3(centre)};
}

// Keep the pre-4.6 compatibility path paired with its original caster.
// Cubes use unprojected lamp coordinates to choose the face in the shader.
inline Lookup forTile(const glm::mat4& camera, const glm::mat4& lampToWorld,
                      const glm::mat4* projection, bool splitCaster)
{
    const glm::mat4 bias(.5f, 0.f, 0.f, 0.f, 0.f, .5f, 0.f, 0.f,
                         0.f, 0.f, .5f, 0.f, .5f, .5f, .5f, 1.f);
    if (!splitCaster)
    {
        const auto view = glm::inverse(lampToWorld);
        const auto world = projection ? bias * *projection * view : view;
        return {world * glm::inverse(camera), glm::vec3(camera * lampToWorld[3])};
    }
    Lookup result = relative(camera, lampToWorld);
    if (projection) result.fromEye = bias * *projection * result.fromEye;
    return result;
}
} // namespace llshadowview
