// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -Wall -Wextra -Werror -O2 world_proxy_test.cpp -o world_proxy_test
#include "../core/world_proxy.h"
#include <iostream>
#include <string>

namespace
{
using namespace render;
using namespace render::world;
using Buffers=std::vector<ProxyBuffer>;
#define verify(...) do { if (!(__VA_ARGS__)) throw std::runtime_error("world proxy line "+std::to_string(__LINE__)); } while (false)

// Two eyes share the lamp. The independently moving object and one fixed
// object both sit in front of it. Detailed person bounds deliberately do
// not predict the per-part projection of the submitted shadow mesh.
Family family(lamps::Id second=40, scene::List excluded={}, bool people=true)
{
    scene::Input s;
    s.world=true;
    s.width=s.height=128;
    s.tick=1;
    s.views={{1,{},false,false,true,{1}},{2,{},false,false,true,{1}}};
    for (unsigned i=0;i<6;++i)
    {
        auto& o=s.objects.emplace_back();
        o.key={100+i,3};
        o.type=1;
        o.enabled=people || i>=3;
        o.low={-.25f,-.5f,-5};
        o.high={.25f,.5f,-4};
        if (i==5)
        {
            o.lamp=scene::Lamp{false,true,true,{1,1,1},{},12,0,0};
            continue;
        }
        if (!i)
        {
            o.avatar=true;
            o.joints={{0,-1,{}}};
        }
        if (i==1 || i==2)
        {
            o.attached=true;
            o.rigged=i==2;
            o.skeleton={100,3};
        }
        for (unsigned j=0;j<(i==0 ? 3u : 1u);++j)
        {
            auto& m=o.surfaces.emplace_back();
            m.family=scene::Family::pbr;
            m.coverage=j==2 ? scene::Coverage::blend : j==1 ? scene::Coverage::mask : scene::Coverage::solid;
            m.base={1,1,1,1};
            m.vertices=m.indices=30;
            m.texture=8;
        }
    }
    scene::Builder builder;
    builder.publish(s);
    ++s.tick;
    s.objects[3].transform.position[0]=.1f;
    auto snapshot=builder.publish(std::move(s));
    const Index total=30*scene::index(snapshot->draws.size());
    std::vector<Asset> assets;
    for (auto& d:snapshot->draws)
    {
        const auto key=snapshot->scene.objects[d.object].key;
        const Range range{30*scene::index(assets.size()),30};
        assets.push_back({key,{8,1},d.face,{1,1},{1,2},range,total,1,texture::Space::srgb});
    }
    texture::Stream images(1,4);
    const texture::Request req{{8,1},1,1,1,0,1,texture::Space::srgb};
    const std::array<uint8_t,4> sample{255,192,128,255};
    verify(images.request(req) && images.accept(req,0,4,sample) && images.submit(req,{1,3},{1,1}));
    verify(images.complete({1,1}).empty());
    light_work::Shadow shadow{};
    shadow.policy=5;
    shadow.pose=40;
    shadow.projection.farDepth=12;
    shadow.excluded=std::move(excluded);
    for (unsigned i=0;i<6;++i) shadow.stamps[i]={1,i+1,1,1};
    const Plane depth{0,0,-1,0}, water{0,1,0,0};
    std::array<Consumer,2> consumers{{
        {{0,{},depth,water,false},{11,0,{{5,shadow}}}},
        {{1,{},depth,water,false},{12,1,{{5,shadow}}}}
    }};
    consumers[1].lights.ordered[0].shadow->pose=second;
    auto result=prepare(snapshot,{1,2},images,assets,consumers);
    verify(result);
    return std::move(*result);
}

ProxyBuffer buffer(const Family& f,lamps::Id pose=40)
{
    return {f.source,pose,{1,pose*2},{1,pose*2+1},15,{
        {{100,3},{0,6},{-.1f,-.1f,-4},{.1f,.1f,-3}},
        {{101,3},{6,3},{3,-.1f,-.1f},{4,.1f,.1f}},
        {{102,3},{9,6},{-.1f,-.1f,3},{.1f,.1f,4}}
    }};
}

void separation()
{
    const auto f=family();
    const auto& frame=*f.source->frame;
    verify(f.lights.compositeParts==scene::List{0,1,2});
    verify(frame.fixed==scene::List{6} && frame.moving==scene::List{0,1,2,3,4,5});
    verify(frame.poses==scene::List{0} && frame.draws[3].pose==scene::none && frame.draws[4].pose==0);
    verify(f.views[0].solid.draws==scene::List{0,1,3,4,5,6});
    verify(f.views[0].afterWater.draws==scene::List{2});
    verify(f.lights.fixed.size()==1 && f.lights.moving.size()==1);
    for (const auto& view:f.lights.views)
        verify(view.ordered.size()==1 && view.ordered[0].moving==0);
    auto b=buffer(f);
    auto jobs=compileMoving(f,Buffers{b});
    verify(jobs && jobs->size()==1);
    const auto& job=jobs->front();
    verify(job.buffer==0 && job.ordinary.size()==1 && job.ordinary[0].draw==5 && job.ordinary[0].faces==1);
    verify(job.proxies.size()==3);
    const unsigned masks[]={1,2,32};
    for (unsigned i=0;i<3;++i)
        verify(job.proxies[i].part==i && job.proxies[i].faces==masks[i]);
    // Keep an explicit empty part distinct from a missing asynchronous result.
    b.parts[1].range={0,0};
    jobs=compileMoving(f,Buffers{b});
    verify(jobs && jobs->at(0).proxies.size()==2 && jobs->at(0).proxies[1].part==2);
    b.parts[2].low={20,20,20};
    b.parts[2].high={21,21,21};
    jobs=compileMoving(f,Buffers{b});
    verify(jobs && jobs->at(0).proxies.size()==1);
    b.parts[2].unknown=true;
    jobs=compileMoving(f,Buffers{b});
    verify(jobs && jobs->at(0).proxies.size()==2 && jobs->at(0).proxies[1].faces==63);
    b.parts[0].low={3.95f,0,-4};
    b.parts[0].high={4.05f,.1f,-4};
    jobs=compileMoving(f,Buffers{b});
    verify(jobs && jobs->at(0).proxies[0].faces==3);
    verify(f.source->bindings[0]->range==Range{0,30} && f.source->bindings[0]->layout.vertices==Handle{1,1});
}

void routing()
{
    const auto f=family(41);
    verify(f.lights.fixed.size()==1 && f.lights.moving.size()==2);
    verify(!compileMoving(f,Buffers{buffer(f)}));
    auto jobs=compileMoving(f,Buffers{buffer(f,41),buffer(f)});
    verify(jobs && jobs->size()==2 && jobs->at(0).buffer==1 && jobs->at(1).buffer==0);
    const auto ex=family(40,{1,3});
    jobs=compileMoving(ex,Buffers{buffer(ex)});
    verify(jobs && jobs->at(0).ordinary.empty() && jobs->at(0).proxies.size()==2);
    verify(jobs->at(0).proxies[0].part==0 && jobs->at(0).proxies[1].part==2);
    const auto room=family(40,{},false);
    jobs=compileMoving(room,{});
    verify(jobs && jobs->size()==1 && jobs->at(0).buffer==scene::none &&
           jobs->at(0).ordinary.size()==1 && jobs->at(0).proxies.empty());
}

void invalid()
{
    const auto f=family();
    verify(!compileMoving(f,{}));
    auto partial=buffer(f);
    partial.parts.pop_back();
    verify(!compileMoving(f,Buffers{partial}));
    const auto reject=[&](auto mutate) {
        Buffers b{buffer(f)};
        mutate(b);
        try { (void)compileMoving(f,b); }
        catch (const std::invalid_argument&) { return; }
        throw std::runtime_error("invalid proxy accepted");
    };
    reject([](auto& b){b[0].source=family().source;});
    reject([](auto& b){b.push_back(b.front());});
    reject([](auto& b){++b[0].parts[2].owner.generation;});
    reject([](auto& b){b[0].parts[1].owner=b[0].parts[0].owner;});
    reject([](auto& b){b[0].parts[1].range.first=3;});
    reject([](auto& b){b[0].parts[2].range.first=UINT32_MAX-1;});
    reject([](auto& b){b[0].parts[0].range.count=4;});
    reject([](auto& b){b[0].parts[0].low[0]=9;});
    reject([](auto& b){b[0].parts[2].high[2]=std::numeric_limits<float>::infinity();});
    reject([](auto& b){b[0].vertices.epoch=2;});
    for (const auto handle:{Handle{1,1},Handle{1,2}})
    {
        reject([&](auto& b){b[0].vertices=handle;});
        reject([&](auto& b){b[0].indices=handle;});
    }
}
}

int main()
{
    separation();
    routing();
    invalid();
    std::cout<<"PASS composite parts, ordinary movers, shared lamp, pose, bounds, exclusions and alias checks\n";
}
