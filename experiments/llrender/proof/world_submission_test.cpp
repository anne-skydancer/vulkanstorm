// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/world_submission.h"
#include <iostream>

using namespace render;
using namespace render::world;
static void check(bool valid)
{
    if (!valid) throw std::runtime_error("world submission failure");
}
template<typename F> static void rejects(F run)
{
    try { run(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("world submission accepted incorrect bindings");
}

int main()
{
    scene::Input s;
    s.tick=1; s.world=true; s.width=128; s.height=128;
    s.views={{1,{},false,false,true,{1}},{2,{},false,false,true,{1}}};
    for (unsigned i=0;i<5;++i)
    {
        scene::Instance& o=s.objects.emplace_back();
        o.key={1+i,1}; o.enabled=true; o.type=1;
        o.low={-.1f,.1f,-4}; o.high={.1f,.5f,-3};
        if (i==4)
        {
            o.lamp=scene::Lamp{false,true,true,{1,1,1},{},9,0,0};
            continue;
        }
        if (i==0) { o.avatar=true; o.joints={{0,-1,{}}}; }
        if (i==1) { o.attached=o.rigged=true; o.skeleton={1,1}; }
        if (i==3) o.type=2; // shadow-only
        auto& m=o.surfaces.emplace_back();
        m.vertices=m.indices=3; m.texture=8;
        m.base={1,1,1,1}; m.family=scene::Family::material;
        m.coverage=i==2 ? scene::Coverage::blend : scene::Coverage::mask;
    }
    scene::Builder builder;
    builder.publish(s);
    s.tick=2;
    auto frame=builder.publish(s);
    std::vector<Asset> mesh;
    for (Index i=0;i<4;++i)
        mesh.push_back({{i+1,1},{8,1},0,{1,1},{1,2},{3*i,3},12,1,texture::Space::srgb,true,true});
    const Plane depth{0,0,-1,0}, water{0,1,0,0};
    light_work::Shadow shadow{};
    shadow.policy=5; shadow.pose=1; shadow.projection.farDepth=10;
    for (unsigned i=0;i<6;++i) shadow.stamps[i]={1,i+1,1,1};
    std::array<Consumer,2> consumers{{
        {{0,{},depth,water,false},{11,0,{{4,shadow}}}},
        {{1,{},depth,water,true},{12,1,{{4,shadow}}}}
    }};
    texture::Stream images(1,8);
    const auto submit=[&](unsigned serial) { return prepare(frame,{1,serial},images,mesh,consumers); };
    texture::Request req{{8,1},1,1,1,0,1,texture::Space::srgb};
    const auto upload=[&](unsigned serial) {
        const std::array<uint8_t,4> sample={255,192,128,255};
        check(images.request(req) && images.accept(req,0,4,sample) &&
              images.submit(req,{1,10+req.revision},{1,serial}));
    };
    upload(1);
    check(!submit(2));
    check(images.complete({1,1}).empty());
    const auto old=submit(3);
    check(old && old->views.size()==2 && old->source->frame->poses.size()==1);
    check(old->views[0].solid.batches.size()==1 && old->views[0].solid.batches[0].count==2);
    check(old->views[0].afterWater.draws==scene::List{2} && old->views[1].beforeWater.draws==scene::List{2});
    check(old->views[0].beforeWater.draws.empty() && old->views[1].afterWater.draws.empty());
    check((old->source->bindings[0]->layout.state&31)==30 && (old->source->bindings[2]->layout.state&31)==13);
    const auto& plan=old->lights;
    check(plan.views.size()==2 && plan.fixed.size()==1 && plan.moving.size()==1);
    lamps::Cache cache;
    auto pending=cache.begin(2,1,5,plan.demands.at(5));
    auto fixed=plan.fixedCasters(5,pending.lights()[0]);
    check(fixed.size()==2 && fixed[1].draw==3 && fixed[1].faces==1 && plan.movingWorldCasters(0).empty());
    check(plan.compositeParts==scene::List{0,1});
    check(cache.finish(pending,std::array{63u}).size()==1);

    // Rejected material, consumer or mesh revisions cannot extend image
    // retirement to serial 99. Switching to a new texture does not alter
    // the already frozen views, including the off-camera caster.
    mesh[1].albedo.generation=2;
    check(!submit(99));
    mesh[1].albedo.generation=1;
    mesh[2].space=texture::Space::linear;
    check(!submit(99));
    mesh[2].space=texture::Space::srgb;
    consumers[1].lights.id=11;
    rejects([&]{submit(99);});
    consumers[1].lights.id=12;
    mesh[3].owner.generation=2;
    rejects([&]{submit(99);});
    mesh[3].owner.generation=1;
    req.revision=2;
    upload(2);
    check(submit(3)->textures[0]->image.id==11);
    check(images.complete({1,2}).empty());
    s.tick=3;
    frame=builder.publish(s);
    for (auto& view:consumers)
        for (auto& stamp:view.lights.ordered[0].shadow->stamps) ++stamp.opaque;
    const auto fresh=submit(4);
    check(fresh && fresh->textures[3]->image.id==12 && old->textures[3]->image.id==11);
    pending=cache.begin(3,1,5,fresh->lights.demands.at(5));
    check(pending.lights()[0].redraw==63 && cache.finish(pending,std::array{63u}).size()==1);
    check(images.complete({1,3})==std::vector<Handle>{{1,11}});
    check(images.evict(req.recipient) && !submit(5));
    check(images.complete({1,4})==std::vector<Handle>{{1,12}} && !images.bytes());

    // Neither readiness nor the mesh of a HUD attachment may stall the
    // independent world publication. A selected projector needs its cookie
    // even if it supplies no shadow.
    s.tick=4;
    for (unsigned i=0;i<4;++i) s.objects[i].hud=true;
    s.objects[3].incomplete=true;
    auto& lamp=*s.objects[4].lamp;
    lamp.projector=true;
    lamp.cookie=9;
    for (auto& v:consumers) v.lights.ordered.front().shadow.reset();
    frame=builder.publish(s);
    check(frame->unresolved.size()==1 && frame->draws.size()==3);
    mesh.resize(3);
    check(!submit(6));
    std::array<Cookie,1> maps{{{{5,1},{9,2},texture::Space::srgb}}};
    const auto lit=[&](unsigned serial) { return prepare(frame,{1,serial},images,mesh,consumers,maps); };
    req.recipient={9,2};
    req.revision=3;
    upload(5);
    check(!lit(6));
    check(images.complete({1,5}).empty() && !submit(6));
    maps[0].owner.generation=3;
    rejects([&]{lit(99);});
    maps[0].owner.generation=1;
    maps[0].image.generation=1;
    check(!lit(99));
    maps[0].image.generation=2;
    maps[0].space=texture::Space::linear;
    check(!lit(99));
    maps[0].space=texture::Space::srgb;
    const auto project=lit(6);
    check(project && project->cookies.size()==1 && project->cookies.at(4).image.id==13);
    check(project->lights.fixed.empty() && project->views[0].solid.draws.empty());
    check(std::none_of(project->textures.begin(),project->textures.end(),[](auto& t){return bool(t);}));
    check(images.evict(req.recipient) && images.complete({1,5}).empty());
    check(images.complete({1,6})==std::vector<Handle>{{1,13}} && !images.bytes());
    std::cout<<"PASS shared light and pose, pending mask, alpha order, shadow-only geometry, HUD isolation and projector cookies\n";
}
