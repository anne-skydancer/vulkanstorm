// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/scene_lists.h"
#include "../../../indra/newview/render_extract/scene.h"

namespace render::adapters
{
// M1SP v1 carries census and face order, not a viewer alpha sort or a
// per-pass visibility result. Preserve that order and the actual masks.
inline scene::Input fromSample(const render_extract::Sample& s)
{
    namespace x=render_extract;
    namespace r=scene;
    r::require(s.world<=1);
    r::Input in;
    in.tick=s.tick;
    in.width=s.width;
    in.height=s.height;
    in.world=s.world!=0;
    in.origin=s.origin;
    for (const auto& v:s.views)
        in.views.push_back({v.camera,v.eye,bool(v.flags&1),bool(v.flags&2),bool(v.flags&256),v.mask});
    for (const auto& w:s.ui) in.ui.push_back({w.depth,w.x,w.y,w.width,w.height});
    const auto transform=[](const x::Transform& t) {
        return r::Transform{t.position,t.rotation,t.scale};
    };
    in.objects.reserve(s.objects.size());
    for (const auto& src:s.objects)
    {
        auto& o=in.objects.emplace_back();
        const auto has=[&](x::Word bits) { return (src.flags&bits)!=0; };
        r::require(src.flags<(1u<<14) && src.nearby<=1 && src.visibleStamp<=1 &&
                   (!has(x::Projector|x::Eligible) || has(x::Light)));
        o.key={src.key.slot,src.key.generation};
        o.skeleton={src.skeleton.slot,src.skeleton.generation};
        o.type=src.type;
        o.lod=src.lod;
        o.enabled=has(x::Enabled);
        o.hidden=has(x::Hidden);
        o.hud=has(x::Hud);
        o.attached=has(x::Attached);
        o.rigged=has(x::Rigged);
        o.avatar=has(x::Avatar);
        o.control=has(x::Control);
        o.impostor=has(x::Impostor);
        o.unknownBounds=has(x::BoundsUnknown);
        o.incomplete=has(x::Incomplete);
        o.missingPose=has(x::PoseUnknown);
        // Only unambiguous SKY and WL_SKY records have no local casters.
        o.casts=(o.type!=1 && o.type!=3) || has(x::Rigged|x::Avatar|x::Attached|x::Light);
        o.low=src.low;
        o.high=src.high;
        o.transform=transform(src.trs);
        if (has(x::Light))
        {
            const auto& l=src.light;
            o.lamp=r::Lamp{has(x::Projector),has(x::Eligible),bool(src.nearby),l.color,
                           l.cone,l.radius,l.falloff,l.cookie};
        }
        o.surfaces.reserve(src.faces.size());
        for (const auto& f:src.faces)
        {
            r::require(f.family<=3 && f.alpha<=3);
            o.surfaces.push_back({f.pool,f.vertices,f.indices,f.texture,f.mip,
                r::Family(f.family),r::Coverage(f.alpha),bool(f.flags&1),bool(f.flags&2),bool(f.flags&4),
                f.cutoff,f.glow,f.base,f.emissive,f.metallic,f.roughness,f.uv});
        }
        o.joints.reserve(src.pose.size());
        for (const auto& j:src.pose) o.joints.push_back({j.index,j.parent,transform(j.local)});
    }
    return in;
}
} // namespace render::adapters
