// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../../experiments/llrender/core/alpha_material.h"
#include <algorithm>

class LLShaderMgr;
namespace render_extract::m5_alpha
{
// One adapter per attempted draw. The viewer's uniform API owns its cache
// across both M5 and non-M5 draws, including inactive uniforms. Preserve
// the intervening texture binds by accepting glTF in three steps.
template<class Slots>
class MaterialWriter
{
    using Packet = render::alpha_material::Packet;
    using Family = render::alpha_material::Family;
    enum class Step { start, minimum, base, done, invalid };
    Step step = Step::start;

    void advance(Step expected, Step next, Family family = Family::unset)
    {
        step = step == expected ? next : Step::invalid;
        packet.family = step == Step::done ? family : Family::unset;
    }

    template<class Shader, class Transform>
    static void upload(Shader& shader, unsigned slot, const Transform& source, Packet::Transform& values)
    {
        float packed[8];
        source.getPacked(packed);
        std::copy_n(packed, values.size(), values.begin());
        shader.uniform4fv(slot, 2, values.data());
    }
public:
    Packet packet{};

    template<class Shader>
    void legacy(Shader& shader, bool material, const float* specular, float environment, float brightness)
    {
        auto& rgba = packet.specular;
        std::copy_n(specular, rgba.size(), rgba.begin());
        packet.environment = environment;
        packet.brightness = brightness;
        shader.uniform4f(Slots::SPECULAR_COLOR, rgba[0], rgba[1], rgba[2], rgba[3]);
        shader.uniform1f(Slots::ENVIRONMENT_INTENSITY, packet.environment);
        shader.uniform1f(Slots::EMISSIVE_BRIGHTNESS, packet.brightness);
        advance(Step::start, Step::done, material ? Family::material : Family::basic);
    }

    template<class Shader>
    void pbrMinimum(Shader& shader, float minimum)
    {
        packet.minimumAlpha = minimum;
        shader.uniform1f(Slots::MINIMUM_ALPHA, packet.minimumAlpha);
        advance(Step::start, Step::minimum);
    }

    template<class Shader, class Transform>
    void pbrBase(Shader& shader, const Transform& base)
    {
        upload(shader, Slots::TEXTURE_BASE_COLOR_TRANSFORM, base, packet.transforms[0]);
        advance(Step::minimum, Step::base);
    }

    template<class Shader, class Transform>
    void pbrShading(Shader& shader, float roughness, float metallic, const float* emissive,
                    const Transform& normal, const Transform& orm, const Transform& emission)
    {
        packet.roughness = roughness;
        packet.metallic = metallic;
        std::copy_n(emissive, packet.emissive.size(), packet.emissive.begin());
        shader.uniform1f(Slots::ROUGHNESS_FACTOR, packet.roughness);
        shader.uniform1f(Slots::METALLIC_FACTOR, packet.metallic);
        shader.uniform3fv(Slots::EMISSIVE_COLOR, 1, packet.emissive.data());
        upload(shader, Slots::TEXTURE_NORMAL_TRANSFORM, normal, packet.transforms[1]);
        upload(shader, Slots::TEXTURE_METALLIC_ROUGHNESS_TRANSFORM, orm, packet.transforms[2]);
        upload(shader, Slots::TEXTURE_EMISSIVE_TRANSFORM, emission, packet.transforms[3]);
        advance(Step::base, Step::done, Family::pbr);
    }
};
using Material = MaterialWriter<LLShaderMgr>;
}
