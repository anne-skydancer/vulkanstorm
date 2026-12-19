// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "world_draws.h"
#include "light_work.h"
#include "texture_stream.h"
#include "material_family.h"

// Assembly runs on the display owner. Workers supply immutable mesh ranges,
// requested material state and preselected light order. Texture completions
// enter only between calls. A blocked family may not publish shadow revisions.
namespace render::world
{
struct Asset
{
    scene::Key owner, albedo;
    Index face;
    Handle vertices, indices;
    Range range;
    Index indexCount;
    std::uint64_t state; // complete immutable descriptor excluding base map and program variant
    texture::Space space;
    bool specular=false, normal=false;
};
struct Consumer
{
    Camera camera;
    light_work::View lights;
};
struct Cookie
{
    scene::Key owner, image;
    texture::Space space;
};
struct Family
{
    World source;
    std::vector<Work> views;
    light_work::Plan lights;
    // Indexed by draw id (empty for HUD) and by selected light object id.
    std::vector<std::optional<texture::Binding>> textures;
    std::map<Index,texture::Binding> cookies;
};

// The low byte identifies the program family even when different families
// share the mesh, texture and material parameter table.
inline std::uint64_t variant(const scene::Surface& surface,const scene::Draw& draw,const Asset& a)
{
    scene::require(a.state && a.state<=UINT64_MAX/256 && draw.coverage!=scene::Coverage::unresolved);
    const bool rigged=draw.pose!=scene::none;
    const auto alpha=draw.coverage==scene::Coverage::blend ? material::Alpha::blend :
        draw.coverage==scene::Coverage::mask ? material::Alpha::mask :
        surface.emissiveAlpha ? material::Alpha::emissive : material::Alpha::opaque;
    const auto code=material::select(alpha,alpha==material::Alpha::blend,a.specular,a.normal,rigged);
    scene::require(surface.family!=scene::Family::unknown);
    return (a.state<<8)|(std::uint64_t(surface.family)<<5)|code.index;
}

// Strict route for a complete packet. A missing input produces no draw or
// shadow publication. The caller can still render independent view families.
// Other formats (e.g. the float M3 control) can call freeze() directly.
inline std::optional<Family> prepare(Snapshot frame,Receipt use,texture::Stream& stream,
                                     std::span<const Asset> assets,std::span<const Consumer> consumers,
                                     std::span<const Cookie> cookies={})
{
    scene::require(frame && frame->scene.world && !consumers.empty() && assets.size()==frame->draws.size());
    for (const auto& d:frame->unresolved)
        if (!frame->scene.objects[d.object].hud) return {};
    Family result;
    std::vector<std::optional<Binding>> bindings(assets.size());
    std::vector<light_work::View> lights;
    result.textures.resize(assets.size());
    for (std::size_t i=0;i<assets.size();++i)
    {
        const auto& a=assets[i];
        const auto& d=frame->draws[i];
        const auto& o=frame->scene.objects[d.object];
        if (o.hud) continue;
        const auto& m=o.surfaces[d.face];
        scene::require(a.owner==o.key && a.face==d.face && a.albedo.slot==m.texture && a.albedo.generation);
        const auto active=stream.lookup(a.albedo);
        if (!active || active->request.space!=a.space) return {};
        const Layout layout{a.vertices,a.indices,active->image,variant(m,d,a)};
        bindings[i]=Binding{a.owner,a.face,layout,a.range,a.indexCount};
        result.textures[i]=*active;
    }
    result.source=freeze(frame,use,std::move(bindings));
    for (const auto& consumer:consumers)
    {
        scene::require(consumer.lights.sceneView==consumer.camera.view);
        result.views.push_back(compile(result.source,consumer.camera));
        lights.push_back(consumer.lights);
    }
    result.lights=light_work::compile(frame,lights);
    // Cookie identity affects direct illumination, independently of
    // whether a projector also requests a shadow or shares its producer.
    std::map<Index,Cookie> provided;
    for (const auto& c:cookies)
    {
        const auto i=frame->bySlot.find(c.owner.slot);
        scene::require(i!=frame->bySlot.end());
        const auto& o=frame->scene.objects[i->second];
        scene::require(o.key==c.owner && o.lamp && o.lamp->cookie && c.image.slot==o.lamp->cookie &&
                       c.image.generation && provided.emplace(i->second,c).second);
    }
    for (const auto& view:result.lights.views)
        for (const auto& light:view.ordered)
        {
            const auto i=light.light;
            if (!frame->scene.objects[i].lamp->cookie || result.cookies.contains(i)) continue;
            const auto found=provided.find(i);
            if (found==provided.end()) return {};
            const auto& c=found->second;
            const auto active=stream.lookup(c.image);
            if (!active || active->request.space!=c.space) return {};
            scene::require(active->image.epoch==use.epoch);
            result.cookies.emplace(i,*active);
        }
    // All fallible selection and resource validation precede pinning. Every
    // pin has the same receipt and owner. No callback can publish between pins.
    const auto pin=[&](const texture::Binding& t) {
        const auto pinned=stream.pin(t.request.recipient,use);
        scene::require(pinned && pinned->image==t.image && pinned->request==t.request);
    };
    for (const auto& t:result.textures) if (t) pin(*t);
    for (const auto& [id,t]:result.cookies) pin(t);
    return result;
}
}
