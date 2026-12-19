// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "world_submission.h"

namespace render::mixed
{
// One entry per scene draw, including unused HUD slots. The packed map
// carries occlusion/roughness/metallic or legacy specular RGB/environment.
// The shaders perform the colour conversions, so all four samplers read
// raw channels from linear storage. A zero key means the map is absent.
struct Maps
{
    scene::Key normal{}, packed{}, emissive{};
    scene::Vec4 specular{1,1,1,1};
    float environment=0, brightness=0;
    std::optional<float> metallic{}, roughness{};
};

struct Material
{
    std::optional<texture::Binding> normal, packed, emissive;
    scene::Vec4 base, specular;
    scene::Vec3 emission;
    float metallic, roughness, cutoff, environment, brightness;
};

struct Submission
{
    // The light scheduler uses the coverage layout in family.source.
    // Each view retains the full material layout in Work::source. Both
    // refer to exactly the same scene, ranges, base maps and receipt.
    world::Family family;
    std::vector<std::optional<Material>> materials;
};

// Keep animated metallic and roughness factors out of stationary-caster
// classification. Stage them alongside the material maps, keyed by face
// until scene admission has established the final draw order.
struct Input
{
    world::Snapshot frame;
    std::vector<Maps> maps;
};
inline Input publish(scene::Builder& builder,scene::Input sceneData)
{
    std::vector<std::vector<std::array<float,2>>> factors(sceneData.objects.size());
    for (std::size_t i=0;i<sceneData.objects.size();++i)
    {
        auto& faces=sceneData.objects[i].surfaces;
        for (std::size_t j=0;j<faces.size();++j)
        {
            auto& m=faces[j];
            if (m.family!=scene::Family::pbr) continue;
            scene::require(scene::finite(m.metallic) && scene::finite(m.roughness));
            if (factors[i].empty()) factors[i].resize(faces.size());
            factors[i][j]={m.metallic,m.roughness};
            m.metallic=m.roughness=0;
        }
    }
    Input result{builder.publish(std::move(sceneData)),{}};
    result.maps.resize(result.frame->draws.size());
    for (std::size_t i=0;i<result.maps.size();++i)
    {
        const auto& d=result.frame->draws[i];
        if (result.frame->scene.objects[d.object].surfaces[d.face].family!=scene::Family::pbr) continue;
        const auto& pair=factors[d.object][d.face];
        result.maps[i].metallic=pair[0];
        result.maps[i].roughness=pair[1];
    }
    return result;
}

namespace detail
{
// The existing layout already compares mesh, albedo and program. Resolve
// the remaining descriptor by exact value once per submission. Image IDs
// are unique among active versions within the same device epoch.
struct Descriptor
{
    std::uint64_t state, normal, packed, emissive;
    scene::Index pose;
    scene::Vec3 position, scale;
    scene::Vec4 rotation;
    std::array<float,5> uv;
    scene::Vec4 base, specular;
    scene::Vec3 emission;
    float metallic, roughness, cutoff, environment, brightness, glow;
    bool fullbright, twoSided;
    auto operator<=>(const Descriptor&) const = default;
};
}

// Asset::state identifies immutable caller state shared by coverage and
// surface draws. Bind additional maps and shading factors here. An absent
// requested map blocks the whole submission, even for an off-camera draw.
inline std::optional<Submission> prepare(world::Snapshot frame,Receipt use,texture::Stream& stream,
                                        std::span<const world::Asset> assets,std::span<const Maps> maps,
                                        std::span<const world::Consumer> consumers,
                                        std::span<const world::Cookie> cookies={})
{
    scene::require(frame && frame->draws.size()==assets.size() && maps.size()==assets.size());
    Submission result;
    result.materials.resize(assets.size());
    auto coverage=std::make_shared<world::Publication>();
    coverage->frame=frame;
    coverage->use=use;
    coverage->bindings.resize(assets.size());
    std::vector<world::Asset> shading(assets.begin(),assets.end());
    std::map<detail::Descriptor,std::uint64_t> states;
    const auto resolve=[&](scene::Key key,std::optional<texture::Binding>& dst) {
        if (key==scene::Key{}) return true;
        scene::require(key.generation);
        dst=stream.lookup(key);
        return dst && dst->image.epoch==use.epoch && dst->request.space==texture::Space::linear;
    };
    const auto id=[](const auto& map){ return map ? map->image.id : 0; };
    for (std::size_t i=0;i<assets.size();++i)
    {
        const auto& d=frame->draws[i];
        const auto& o=frame->scene.objects[d.object];
        if (o.hud) continue;
        const auto& m=o.surfaces[d.face];
        const auto& keys=maps[i];
        auto& a=shading[i];
        if (a.space!=texture::Space::linear) return {};
        auto& b=result.materials[i].emplace();
        if (!resolve(keys.normal,b.normal) || !resolve(keys.packed,b.packed) ||
            !resolve(keys.emissive,b.emissive) || (a.normal && !b.normal) ||
            (a.specular && !b.packed)) return {};
        b.base=m.base;
        b.specular=keys.specular;
        b.emission=m.emissive;
        b.metallic=keys.metallic.value_or(m.metallic);
        b.roughness=keys.roughness.value_or(m.roughness);
        b.cutoff=m.cutoff;
        b.environment=keys.environment;
        b.brightness=keys.brightness;
        scene::check(b.specular);
        scene::check(std::array{b.metallic,b.roughness,b.environment,b.brightness});

        const auto& t=o.transform;
        const detail::Descriptor desc{a.state,id(b.normal),id(b.packed),id(b.emissive),
            d.pose,t.position,t.scale,t.rotation,m.uv,b.base,b.specular,b.emission,
            b.metallic,b.roughness,b.cutoff,b.environment,b.brightness,m.glow,m.fullbright,m.twoSided};
        // A descriptor index is local to this publication. Never pass it
        // to the cross-frame fixed shadow cache as a revision.
        a.specular=a.normal=false;
        const auto state=world::variant(m,d,a);
        coverage->bindings[i]=world::Binding{a.owner,a.face,{a.vertices,a.indices,{},state},a.range,a.indexCount};
        a.normal=bool(b.normal);
        a.specular=bool(b.packed);
        a.state=states.try_emplace(desc,i+1).first->second;
    }

    // The owner cannot publish textures between validation and pinning.
    // world::prepare validates the remaining mesh, views and cookies before
    // it pins anything. All additional allocations are already complete.
    auto family=world::prepare(frame,use,stream,shading,consumers,cookies);
    if (!family) return {};
    for (std::size_t i=0;i<assets.size();++i)
    {
        if (!result.materials[i]) continue;
        const auto& b=*result.materials[i];
        coverage->bindings[i]->layout.atlas=family->textures[i]->image;
        for (auto map:{&b.normal,&b.packed,&b.emissive}) if (*map)
        {
            const auto pinned=stream.pin((*map)->request.recipient,use);
            scene::require(pinned && pinned->image==(*map)->image && pinned->request==(*map)->request);
        }
    }
    family->source=std::move(coverage);
    result.family=std::move(*family);
    return result;
}
}
