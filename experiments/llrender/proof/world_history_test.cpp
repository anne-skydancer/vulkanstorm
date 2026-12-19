// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -Wall -Wextra -Werror -O2 world_history_test.cpp -o world_history_test
#include "../core/world_history.h"
#include <iostream>

namespace w=render::world;
namespace s=render::scene;
namespace t=render::texture;
namespace l=render::lamps;
using render::light_work::Shadow;
using s::Index;
using l::Id;
using l::Mask;
static void check(bool valid,int line)
{
    if (!valid) throw std::runtime_error("shadow history mismatch at "+std::to_string(line));
}
#define CHECK(...) check((__VA_ARGS__),__LINE__)
template<class Fn> void reject(Fn run)
{
    try { run(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid history update accepted");
}

namespace
{
constexpr Mask front=1,right=2,left=4,up=8,all=63;
struct Room
{
    s::Input input;
    s::Builder builder;
    w::Snapshot frame;
    std::array<w::Asset,4> assets{};
    Shadow shadow{};
    w::ShadowHistory history;
    std::map<Id,l::Cache> caches;
    std::unique_ptr<t::Stream> stream;
    Id epoch=0,serial=0;
    bool submit=true;

    // Publication order differs from draw order. Only the lamp and the
    // final moving caster occur in either beauty view's type mask.
    Room()
    {
        input.world=true; input.width=input.height=512;
        input.views={{0,{},false,false,true,{1}},{4,{30,0,20},false,false,true,{1}}};
        auto& lamp=input.objects.emplace_back();
        lamp.key={1,1}; lamp.enabled=true; lamp.type=1;
        lamp.lamp=s::Lamp{false,true,true,{1,1,1},{},12,0,0};
        const s::Vec3 centers[]={{0,0,-5},{5,0,0},{-5,0,0},{0,5,0}};
        const s::Coverage modes[]={s::Coverage::mask,s::Coverage::blend,s::Coverage::solid,s::Coverage::mask};
        for (Index i=0;i<4;++i)
        {
            auto& o=input.objects.emplace_back();
            o.key={2+i,1}; o.type=i==3 ? 1 : 7; o.enabled=true;
            o.attached=i==3;
            for (int k=0;k<3;++k)
            {
                o.low[k]=centers[i][k]-.2f;
                o.high[k]=centers[i][k]+.2f;
            }
            auto& m=o.surfaces.emplace_back();
            m.vertices=m.indices=3; m.texture=10+i; m.base={1,1,1,1};
            m.family=s::Family::pbr; m.coverage=modes[i];
            assets[i]={o.key,{10+i,1},0,{1,100},{1,101},{i*3,3},18,1,t::Space::srgb};
        }
        shadow.policy=5; shadow.pose=1; shadow.projection.farDepth=12;
        for (unsigned i=0;i<6;++i) shadow.stamps[i]={1,100+i,1,1};
        publish(); publish();
        device();
    }

    void publish()
    {
        ++input.tick;
        frame=builder.publish(input);
    }
    // Refinement goes through the real request and fence lifecycle.
    // No corresponding change to any caller-provided lamp version.
    void upload(Index i,Id version,bool ready=true)
    {
        t::Request r{assets[i].albedo,version,2,2,version==1 ? 1u : 0u,1,t::Space::srgb};
        const std::array<std::uint8_t,16> rgba{};
        CHECK(stream->request(r) && stream->accept(r,r.firstMip,8,rgba));
        ++serial;
        CHECK(stream->submit(r,{epoch,1000+serial},{epoch,serial}));
        if (ready) stream->complete({epoch,serial});
    }
    void device()
    {
        stream=std::make_unique<t::Stream>(++epoch,4096);
        for (Index i=0;i<4;++i)
        {
            assets[i].vertices.epoch=assets[i].indices.epoch=epoch;
            upload(i,1);
        }
    }
    w::Family prepare()
    {
        const w::Plane depth{0,0,-1,0},water{0,1,0,0};
        std::array<w::Consumer,2> consumers{{
            {{0,{},depth,water,false},{9,0,{}}},
            {{1,{},depth,water,true},{10,1,{}}}
        }};
        if (submit)
            for (auto& v:consumers) v.lights.ordered.push_back({0,shadow});
        std::vector<w::Asset> list;
        for (const auto& d:frame->draws)
        {
            const auto key=frame->scene.objects.at(d.object).key;
            auto a=assets.at(key.slot-2);
            a.owner=key;
            list.push_back(a);
        }
        std::vector<w::Cookie> cookies;
        const auto& lamp=frame->scene.objects[0];
        if (lamp.lamp->cookie)
            cookies.push_back({lamp.key,assets[2].albedo,assets[2].space});
        auto v=w::prepare(frame,{epoch,++serial},*stream,list,consumers,cookies);
        CHECK(v && v->views.size()==2 && v->lights.fixed.size()==std::size_t(submit));
        return std::move(*v);
    }
    w::ShadowHistory::Stats step(Mask expected,bool fail=false)
    {
        auto v=prepare();
        const auto stats=history.update(v);
        auto& plan=v.lights;
        auto& cache=caches[shadow.policy];
        auto pending=cache.begin(serial,epoch,shadow.policy,plan.demands[shadow.policy]);
        if (!submit)
        {
            CHECK(!expected && pending.lights().empty() && cache.finish(pending,{}).empty());
            return stats;
        }
        CHECK(pending.lights().size()==1 && plan.views[0].ordered[0].fixed==plan.views[1].ordered[0].fixed);
        const auto& group=pending.lights()[0];
        CHECK(plan.producer(shadow.policy,group)==0);
        CHECK(group.redraw==expected);
        const auto fixed=plan.fixedCasters(shadow.policy,group);
        CHECK(expected || fixed.empty());
        for (auto c:fixed) CHECK(c.faces && !(c.faces&~expected));
        for (int j=0;j<6;++j)
        {
            const auto& a=group.request.stamps[j];
            const auto& b=shadow.stamps[j];
            CHECK(a.opaque && a.allocation==b.allocation && a.projection==b.projection && a.tint==b.tint);
        }
        const auto submitted=cache.finish(pending,std::array{fail ? 0u : expected});
        CHECK(submitted.size()==std::size_t(!fail));
        return stats;
    }
};

static void revisions()
{
    Room room;
    CHECK(room.step(all).revisedFaces==6);
    CHECK(room.step(0).overlapTests==0);
    room.upload(0,2,false);
    const Id fence=room.serial;
    CHECK(room.step(0).changedBounds==0);
    room.stream->complete({room.epoch,fence});
    CHECK(room.step(front).revisedFaces==1);
    room.upload(1,2);
    room.step(right,true); // partial lamp must not publish
    CHECK(room.step(all).revisedFaces==0); // retry belongs to Cache
    room.upload(2,2); // solid albedo does not affect shadow coverage
    room.upload(3,2); // moving caster does not invalidate fixed depth
    ++room.shadow.pose;
    CHECK(room.step(0).overlapTests==0);
    ++room.assets[0].albedo.generation;
    room.upload(0,1);
    room.step(front);
    ++room.assets[1].vertices.id;
    room.step(right);
    ++room.assets[1].indices.id;
    room.step(right);
    room.assets[2].range.first=12;
    room.step(left);
    ++room.assets[0].state;
    room.step(front);
    room.assets[0].normal=true;
    room.step(front);
    room.shadow.excluded={1};
    room.step(front);
    room.upload(0,2);
    CHECK(room.step(0).overlapTests==0);
    room.shadow.excluded.clear();
    room.step(front);
    room.input.objects[0].lamp->cookie=room.assets[2].albedo.slot;
    room.publish();
    CHECK(room.step(0).changedBounds==0);
    ++room.shadow.stamps[1].opaque;
    ++room.shadow.stamps[4].allocation;
    ++room.shadow.stamps[5].tint;
    room.step(right|16|32);
    room.shadow.projection.apex[2]+=.01; // unchanged incoming projection number
    room.step(all);
    room.shadow.policy=6;
    room.step(all);
    room.shadow.policy=5;
    room.step(all);
    room.submit=false;
    room.step(0);
    room.upload(1,3);
    room.step(0);
    room.submit=true;
    room.step(all);
    room.device();
    CHECK(room.step(all).revisedFaces==6);
    room.history.reset();
    room.step(all);
    room.input.origin[0]=256.;
    room.publish();
    room.step(all);
    room.publish();
    room.step(front|right|left);
    ++room.input.tick; // skipped packet forces a reset
    room.publish();
    room.step(all);
}
static void transitions()
{
    Room room;
    room.step(all);
    auto& o=room.input.objects[1];
    o.transform.position={0,5,5};
    o.low={-.1f,4.9f,-.1f}; o.high={.1f,5.1f,.1f};
    room.publish();
    room.step(front);
    room.publish();
    room.step(up);
    o.surfaces[0].twoSided=true;
    room.publish();
    room.step(up);
    room.publish();
    room.step(up);
    o.casts=false;
    room.publish();
    room.step(up);
    o.casts=true;
    room.publish();
    room.step(0);
    room.publish();
    room.step(up);
    ++o.key.generation;
    room.publish();
    room.step(up);
    room.publish();
    room.step(up);
    room.input.objects.erase(room.input.objects.begin()+1);
    room.publish();
    room.step(up);
    room.publish();
    CHECK(room.step(0).overlapTests==0);
    ++room.input.objects[0].key.generation;
    room.publish();
    room.step(all);
    // Reject a disagreement before committing even the first token.
    auto bad=room.prepare();
    ++bad.lights.demands.at(5)[0].stamps[0].allocation;
    reject([&]{room.history.update(bad);});
    room.step(0);
}

static void projections()
{
    Room room;
    auto other=room.input.objects[0];
    other.key={21,1};
    room.input.objects.push_back(other);
    room.publish();
    auto tick=[&](Mask a,Mask b,std::size_t tests) {
        const w::Plane depth{0,0,-1,0},water{0,1,0,0};
        auto turned=room.shadow;
        // Only the second consumer requests the rotated light. The same
        // world caster is forward for one lamp and right for the other.
        turned.projection.right={0,0,-1};
        turned.projection.forward={-1,0,0};
        std::array<w::Consumer,2> consumers{{
            {{0,{},depth,water,false},{9,0,{{0,room.shadow}}}},
            {{1,{},depth,water,true},{10,1,{{5,turned},{0,room.shadow}}}}
        }};
        auto v=w::prepare(room.frame,{room.epoch,++room.serial},*room.stream,room.assets,consumers);
        CHECK(v && v->lights.fixed.size()==2);
        auto stats=room.history.update(*v);
        CHECK(stats.overlapTests==tests);
        auto& cache=room.caches[5];
        auto pending=cache.begin(room.serial,room.epoch,5,v->lights.demands.at(5));
        CHECK(pending.lights().size()==2);
        CHECK(pending.lights()[0].redraw==a && pending.lights()[1].redraw==b);
        CHECK(cache.finish(pending,std::array{a,b}).size()==2);
    };
    tick(all,all,0);
    tick(0,0,0);
    room.upload(0,2);
    tick(front,right,2);
    tick(0,0,0);
}
}

int main()
try
{
    revisions();
    transitions();
    projections();
    std::cout<<"PASS fixed shadow history, masked and blended refinements, movement, return and retry\n";
    return 0;
}
catch (const std::exception& e)
{
    std::cerr<<e.what()<<'\n';
    return 1;
}
