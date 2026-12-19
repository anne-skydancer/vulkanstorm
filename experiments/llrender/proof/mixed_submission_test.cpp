// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -Wall -Wextra -Werror -O2 mixed_submission_test.cpp -o mixed_submission_test
#include "../core/mixed_submission.h"
#include "../core/world_history.h"
#include <iostream>

namespace
{
using namespace render;
using texture::Space;
using scene::Key;
using scene::Index;
using Id=std::uint64_t;
void check(bool valid,int line)
{
    if (!valid) throw std::runtime_error("mixed submission failed at "+std::to_string(line));
}
#define CHECK(...) check(bool((__VA_ARGS__)),__LINE__)
template<class Fn> void reject(Fn fn)
{
    try { fn(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid mixed material accepted");
}

struct Room
{
    scene::Builder builder;
    scene::Input input;
    mixed::Input packet;
    std::vector<world::Asset> assets;
    std::array<world::Consumer,2> consumers;
    texture::Stream images{1,128};
    Id image=20;
    world::ShadowHistory history;
    lamps::Cache cache;

    Room()
    {
        input.world=true; input.width=input.height=512;
        input.views={{0,{},false,false,true,{1}},{1,{},false,false,true,{1}}};
        for (Index i=0;i<5;++i)
        {
            auto& o=input.objects.emplace_back();
            o.key={1+i,1}; o.enabled=true; o.type=i==3?2:1;
            o.low={-.25f,-.1f,-4}; o.high={.25f,.2f,-3};
            o.hud=i==2;
            if (i==4)
            {
                o.lamp=scene::Lamp{false,true,true,{1,1,1},{},12,0,0};
                continue;
            }
            if (i==1) { o.avatar=true; o.joints={{0,-1,{}}}; }
            for (Index j=0;j<(i<=1?3u:1u);++j)
            {
                auto& m=o.surfaces.emplace_back();
                m.vertices=m.indices=3; m.texture=8;
                m.family=i==1 ? scene::Family::material : scene::Family::pbr;
                m.coverage=i==1 ? (j==0?scene::Coverage::solid:scene::Coverage::blend) :
                                  scene::Coverage::mask;
                m.base={.2f,.4f,.6f,1}; m.emissive={.5f,.3f,.1f}; m.cutoff=.5f;
                m.metallic=.7f; m.roughness=.3f;
            }
        }
        const world::Plane depth{0,0,-1,0},water{0,1,0,0};
        light_work::Shadow shadow{};
        shadow.policy=5; shadow.pose=1; shadow.projection.farDepth=12;
        for (unsigned j=0;j<6;++j) shadow.stamps[j]={1,1+j,1,1};
        consumers={world::Consumer{{0,{},depth,water,false},{9,0,{{4,shadow}}}},
                   world::Consumer{{1,{},depth,water,true},{10,1,{{4,shadow}}}}};
        publish(); publish();
        for (Index slot=8;slot<=13;++slot) upload({slot,1},1,1);
        upload({14,1},1,1,Space::srgb);
        CHECK(images.complete({1,1}).empty());
    }
    void publish()
    {
        ++input.tick;
        packet=mixed::publish(builder,input);
        const auto& draws=packet.frame->draws;
        CHECK(draws.size()==8);
        assets.clear();
        for (Index i=0;i<draws.size();++i)
        {
            const auto& d=draws[i];
            const auto& o=input.objects[d.object];
            auto& m=packet.maps[i];
            m.normal={9,1}; m.packed={10,1};
            if (d.object!=1) m.emissive={11,1};
            if (d.object==2) m.emissive={99,1}; // HUD intentionally missing
            if (d.object==3) m.emissive={13,1}; // shadow-only
            m.specular={.1f,.2f,.3f,.4f}; m.environment=.6f; m.brightness=.25f;
            assets.push_back({o.key,{8,1},d.face,{1,1},{1,2},{i*3,3},24,7,Space::linear});
        }
    }
    void upload(Key k,Id revision,Id serial,Space space=Space::linear)
    {
        const texture::Request req{k,revision,1,1,0,1,space};
        const std::array<std::uint8_t,4> sample={127,63,254,255};
        CHECK(images.request(req) && images.accept(req,0,4,sample));
        CHECK(images.submit(req,{1,++image},{1,serial}));
    }
    auto prepare(Id serial)
    {
        return mixed::prepare(packet.frame,{1,serial},images,assets,packet.maps,consumers);
    }
    mixed::Submission submit(Id serial,unsigned faces)
    {
        auto result=prepare(serial);
        CHECK(result);
        auto& f=result->family;
        const auto stats=history.update(f);
        CHECK(stats.revisedFaces==unsigned(std::popcount(faces)));
        const auto frame=cache.begin(serial,1,5,f.lights.demands.at(5));
        CHECK(frame.lights().size()==1 && frame.lights()[0].redraw==faces);
        CHECK(cache.finish(frame,std::array{faces}).size()==1);
        return std::move(*result);
    }
};

void response()
{
    Room r;
    auto first=r.submit(2,63);
    const auto& f=first.family;
    CHECK(f.views.size()==2 && f.lights.fixed.size()==1);
    CHECK(f.source->frame==f.views[0].source->frame && f.views[0].source==f.views[1].source);
    CHECK(f.textures[0]->request.recipient==Key{8,1} && !first.materials[6] && !f.textures[6]);
    const auto& m=*first.materials[0];
    CHECK(m.normal->image.id==22 && m.packed->image.id==23 && m.emissive->image.id==24);
    CHECK(m.metallic==.7f && m.roughness==.3f && m.cutoff==.5f && m.base[2]==.6f && m.emission[0]==.5f);
    const auto& legacy=*first.materials[3];
    CHECK(!legacy.emissive && legacy.specular[3]==.4f && legacy.environment==.6f && legacy.brightness==.25f);
    for (const auto& view:f.views)
    {
        CHECK(view.solid.draws==scene::List{0,1,2,3});
        CHECK(view.solid.batches.size()==2 && view.solid.batches[0].count==3);
        CHECK((view.solid.batches[0].layout.state&255)==(3*32+14));
        CHECK((view.solid.batches[1].layout.state&255)==(2*32+28));
        CHECK(view.beforeWater.draws==scene::List{4,5} && view.afterWater.draws==view.beforeWater.draws);
        CHECK(view.beforeWater.batches.size()==1 && (view.beforeWater.batches[0].layout.state&31)==29);
        for (auto id:view.solid.draws)
        {
            const auto& full=*view.source->bindings[id];
            const auto& depth=*f.source->bindings[id];
            CHECK(full.layout.vertices==depth.layout.vertices && full.layout.indices==depth.layout.indices);
            CHECK(full.layout.atlas==depth.layout.atlas && full.range==depth.range);
        }
    }

    // Alter one middle draw. The equal neighbors stay on opposite sides
    // of that draw. Their shading records can still share a descriptor.
    r.input.objects[0].surfaces[1].metallic=.2f;
    r.publish();
    auto changed=r.submit(3,0);
    CHECK(changed.materials[1]->metallic==.2f && first.materials[1]->metallic==.7f);
    const auto& split=changed.family.views[0].solid.batches;
    CHECK(split.size()==4 && split[0].layout==split[2].layout && split[1].layout!=split[0].layout);
    r.packet.maps[1].metallic=.7f;
    r.packet.maps[1].packed={12,1};
    CHECK(r.submit(4,0).family.views[0].solid.batches.size()==4);
    r.packet.maps[1].packed={10,1};
    r.packet.maps[1].emissive={};
    r.packet.maps[4].brightness=.15f;
    const auto flags=r.submit(5,0);
    CHECK(flags.family.views[0].solid.batches.size()==4 && flags.family.views[1].beforeWater.batches.size()==2);
    r.packet.maps[1].emissive={11,1};
    r.packet.maps[1].normal={};
    CHECK((r.submit(6,0).family.views[0].solid.batches[1].layout.state&31)==6);
    r.packet.maps[1].normal={9,1};
    CHECK(r.submit(7,0).family.views[0].solid.batches.size()==2);
    ++r.assets[0].state; // coverage state is still authoritative
    CHECK(r.submit(8,1).family.views[0].solid.batches.size()==3);
}

void streaming()
{
    Room r;
    const auto old=r.submit(3,63);
    for (Index i=9;i<=11;++i) r.upload({i,1},2,4);
    const auto pending=r.submit(5,0);
    CHECK(pending.materials[0]->packed->request.revision==1);
    CHECK(r.images.complete({1,4}).empty());
    const auto fresh=r.submit(6,0);
    CHECK(fresh.materials[0]->packed->request.revision==2 && old.materials[0]->packed->request.revision==1);
    CHECK(fresh.materials[3]->normal->image!=old.materials[3]->normal->image);
    CHECK(fresh.materials[0]->emissive->image!=old.materials[0]->emissive->image);
    CHECK(r.images.complete({1,5})==std::vector<Handle>{{1,22},{1,23},{1,24}});
    r.upload({8,1},2,7);
    CHECK(r.images.complete({1,7})==std::vector<Handle>{{1,21}});
    CHECK(r.submit(8,1).family.textures[0]->request.revision==2);
    CHECK(r.images.evict({13,1}) && !r.prepare(99)); // off-camera material still required
    CHECK(r.images.complete({1,7}).empty());
    CHECK(r.images.complete({1,8})==std::vector<Handle>{{1,26}});
}

void invalid()
{
    Room r;
    auto& m=r.packet.maps[7];
    const auto good=m;
    m.normal={9,2};
    CHECK(!r.prepare(99));
    m=good; m.emissive={14,1};
    CHECK(!r.prepare(99));
    m=good; m.packed={10,0};
    reject([&]{r.prepare(99);});
    m=good; m.specular[0]=std::numeric_limits<float>::quiet_NaN();
    reject([&]{r.prepare(99);});
    m=good; m.roughness=std::numeric_limits<float>::infinity();
    reject([&]{r.prepare(99);});
    m=good; m.packed={};
    r.assets[7].specular=true;
    CHECK(!r.prepare(99));
    m=good; r.assets[7].space=Space::srgb;
    CHECK(!r.prepare(99));
    r.assets[7].space=Space::linear; ++r.assets[7].owner.generation;
    reject([&]{r.prepare(99);});
    --r.assets[7].owner.generation;
    r.consumers[1].lights.id=r.consumers[0].lights.id;
    reject([&]{r.prepare(99);});
    r.consumers[1].lights.id=10;
    r.packet.maps.pop_back();
    reject([&]{r.prepare(99);});
    // No earlier resource may have inherited the rejected serial 99.
    for (Index i=8;i<=14;++i) CHECK(r.images.evict({i,1}));
    CHECK(r.images.complete({1,1}).size()==7 && !r.images.bytes());
}
}

int main()
try
{
    response();
    streaming();
    invalid();
    std::cout<<"PASS mixed materials, ordered spans, view sharing, coverage history and fenced map revisions\n";
    return 0;
}
catch (const std::exception& e)
{
    std::cerr<<e.what()<<'\n';
    return 1;
}
