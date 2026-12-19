// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Compile the viewer's output requests before choosing the backend. CPU
// list generation and posed vertex uploads are imports. A pass here is
// an ordered group, expandable into a backend's concrete raster commands.
#include "frame_plan.h"
#include "presentation.h"
#include <unordered_set>

namespace render::views
{
using output::Tap;
using output::allow;
using Word = output::Word;

enum class Family { main, mirror, probe, preview, bake, map, tile, panorama, login };
enum class Point { unshadowed, dense, virtualPages };
struct Features
{
    Point point=Point::unshadowed;
    bool transmission=false, water=true, updateFixed=true;
};
struct View
{
    Word id;
    Family family;
    Word requested; // Tap bits. An on-screen display implicitly roots its display product.
    Word permitted;
    bool present=false;
    Word reflect=0; // ID of this frame's mirror. Probes read only the prior complete set.
    bool underWater=false;
};
struct Graph
{
    std::vector<Pass> passes;
    std::vector<Version> imports;
    std::vector<std::string> roots;
    Plan plan;
};

inline std::string prefix(Word id) { return "v"+std::to_string(id)+"/"; }

inline Graph declare(std::span<const View> views, Features f)
{
    using W=Write;
    using A=Access;
    if (views.empty() || views.size()>256 ||
        (f.point!=Point::unshadowed && f.point!=Point::dense && f.point!=Point::virtualPages))
        throw std::invalid_argument("invalid view family");
    Graph g;
    std::unordered_map<Word,Family> ids;
    bool presenter=false;
    for (const auto& v:views)
    {
        if (!v.id || !ids.emplace(v.id,v.family).second || (v.requested & ~v.permitted) ||
            (!v.requested && !v.present && v.family!=Family::mirror))
            throw std::invalid_argument("invalid view or restricted tap");
        if (v.present)
        {
            if (presenter || (v.family!=Family::main && v.family!=Family::login) ||
                !(v.permitted & allow(Tap::display))) throw std::invalid_argument("invalid presentation owner");
            presenter=true;
        }
    }

    // One policy-compatible family shares posed geometry. The fixed caster
    // set and the dynamic lamp proxy stream have independent identity.
    g.imports={{"beauty",W::buffer},{"proxy",W::buffer},{"fixed",W::buffer},
               {"previousProbes",W::texture},{"priorPages",W::texture},{"requests",W::buffer}};
    auto& p=g.passes;
    const auto sample=[](const std::string& n){return Input{n,A::sample};};
    const auto draw=[](const std::string& n){return Input{n,A::vertex};};
    p.push_back({"directional",{draw("beauty"),draw("fixed")},{{"sun",W::depth}}});
    const bool reference=f.point==Point::unshadowed && !f.transmission;
    if (reference)
        p.push_back({"twoSlots",{draw("beauty"),draw("fixed")},{{"spots",W::depth}}});
    else
    {
        const auto producer=f.point==Point::virtualPages?"fixedPages":
                            f.point==Point::dense?"fixedCube":"fixedProjectors";
        if (f.updateFixed)
        {
            // The producer targets only individual dirty faces. Never
            // bind the retained atlas as a clear-on-load raster target.
            p.push_back({producer,{draw("fixed"),{"requests",A::storage}},{{"delta",W::depth}}});
            // Host publication pairs retained faces with successful
            // writes. The table excludes incomplete light groups.
            p.push_back({"publishFixed",{sample("priorPages"),sample("delta"),{"requests",A::storage}},
                         {{"staticDepth",W::depth},{"readyLights",W::storageBuffer}}});
        }
        else g.imports.insert(g.imports.end(),{{"staticDepth",W::texture},{"readyLights",W::buffer}});
        p.push_back({"movingLamps",{draw("proxy")},{{"movingDepth",W::depth}}});
        if (f.transmission)
            p.push_back({"sheets",{draw("fixed"),draw("proxy")},{{"transmission",W::color}}});
    }

    std::vector<std::string> exports;
    std::string screen;
    for (const auto& v:views)
    {
        const auto s=prefix(v.id);
        const auto want=[&](Tap t){return (v.requested&allow(t))!=0;};
        if (v.reflect && (v.family!=Family::main || !ids.contains(v.reflect) ||
                           ids.at(v.reflect)!=Family::mirror))
            throw std::invalid_argument("invalid reflection dependency");
        Word supported=0;
        auto expose=[&](Tap tap,const std::string& name){
            supported|=allow(tap);
            if (!want(tap)) return;
            auto id=s+"export/"+name;
            p.push_back({id,{{s+name,A::copyTexture}},{}}); // ticket is a side effect
            exports.push_back(id);
            g.roots.push_back(id);
        };
        auto color=[&](const std::string& name,std::vector<Input> inputs) {
            p.push_back({s+name,std::move(inputs),{{s+name,W::color}}});
        };
        auto local=[&](const std::string& name){return sample(s+name);};
        auto list=[&](const std::string& name) {
            g.imports.push_back({s+name,W::buffer});
            return draw(s+name);
        };
        auto finish=[&] {
            color("display",{local("hud"),list("uiDraws")});
            expose(Tap::display,"display");
            if (v.present) screen=s+"display";
        };
        switch (v.family)
        {
        case Family::login:
            color("hud",{list("background")});
            finish();
            break;
        case Family::bake:
            color("bake",{list("orderedLayers")});
            expose(Tap::bake,"bake");
            break;
        case Family::map:
            color("map",{list("mapTiles")});
            expose(Tap::world,"map");
            break;
        case Family::main: case Family::probe: case Family::mirror:
        case Family::preview: case Family::tile: case Family::panorama:
        {
            // Lists include masks, materials, transforms and view exclusions.
            // Picking uses its own surface semantics, independent of lighting.
            p.push_back({s+"opaque",{draw("beauty"),list("visible")},
                         {{s+"surface",W::color},{s+"depth",W::depth}}});
            expose(Tap::depth,"depth");
            std::vector<Input> light={local("surface"),local("depth"),sample("previousProbes"),
                                      sample("sun"),list("eligibleLights")};
            if (reference) light.push_back(sample("spots"));
            else
            {
                light.push_back(sample("staticDepth"));
                light.push_back({"readyLights",A::storage});
                light.push_back(sample("movingDepth"));
                if (f.transmission) light.push_back(sample("transmission"));
            }
            color("lit",std::move(light));
            color("skyFog",{local("lit"),local("depth"),list("environment")});
            if (f.water)
            {
                color("far",{local("skyFog"),local("depth"),list(v.underWater?"above":"below")});
                std::vector<Input> water={local("far"),local("depth"),list("waterSurface")};
                if (v.reflect) water.push_back(sample(prefix(v.reflect)+"linear"));
                color("water",std::move(water));
                color("linear",{local("water"),local("depth"),list(v.underWater?"below":"above")});
            }
            else color("linear",{local("skyFog"),local("depth"),list("allAlpha")});
            if (v.family==Family::probe || v.family==Family::mirror)
            {
                expose(Tap::probe,"linear");
                break;
            }
            color("world",{local("linear"),local("depth"),list("postPolicy")});
            expose(v.family==Family::preview?Tap::preview:Tap::world,"world");
            if (v.family==Family::main || v.family==Family::preview)
            {
                color("pick",{draw("beauty"),list("pickable")});
                expose(Tap::pick,"pick");
            }
            if (v.family==Family::main)
            {
                color("hud",{local("world"),list("hudDraws")});
                expose(Tap::hud,"hud");
                finish();
            }
            break;
        }
        default: throw std::invalid_argument("unknown view family");
        }
        if (v.requested&~supported) throw std::invalid_argument("unsupported output for view");
    }
    if (presenter)
    {
        p.push_back({"present",{sample(screen)},{},exports});
        g.roots.push_back("present");
    }
    g.plan=compile(g.passes,g.imports,g.roots);
    return g;
}
}
