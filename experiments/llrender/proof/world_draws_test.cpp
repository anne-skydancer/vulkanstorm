// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -Wall -Wextra -Werror -O2 world_draws_test.cpp -o world_draws_test
#include "../core/world_draws.h"
#include <iostream>
#include <random>
#include <string>

namespace
{
using namespace render;
using namespace render::world;
using scene::Coverage;
using scene::List;
using Bindings=std::vector<std::optional<Binding>>;
constexpr Layout layout{{7,1},{7,2},{7,3},4};
constexpr Receipt frameUse{7,29};
constexpr Plane water{0,0,1,0}, depth{0,1,0,0};

#define verify(...) do { if (!(__VA_ARGS__)) throw std::runtime_error("world draws line "+std::to_string(__LINE__)); } while (false)

template<class Fn> void rejects(Fn fn)
{
    try { fn(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("unsafe packet accepted");
}

void indices()
{
    List packed{1,1,1};
    verify(append(packed,List{4,5,6},-4,3)==Range{3,3});
    verify(append(packed,List{0,1,2},1,4)==Range{6,3});
    verify(packed==List{1,1,1,0,1,2,1,2,3});
    const List snapshot=packed;
    rejects([&]{append(packed,List{2,1,0},-1,3);});
    rejects([&]{append(packed,List{1,2,3},1,4);});
    rejects([&]{append(packed,List{0,0,UINT32_MAX},1,UINT32_MAX);});
    rejects([&]{append(packed,List{0,1},0,3);});
    rejects([&]{append(packed,List{},0,3);});
    verify(packed==snapshot);
    // The local span can alias a packed allocation that grows.
    verify(append(packed,std::span<const Index>(packed).subspan(3,3),3,6)==Range{9,3});
    verify(packed==List{1,1,1,0,1,2,1,2,3,3,4,5});
}

scene::Input sceneInput()
{
    scene::Input s;
    s.world=true;
    s.tick=1;
    s.width=640;
    s.height=360;
    s.views={{1,{},false,false,false,{1}},{2,{},false,true,false,{1}},
             {3,{},true,false,false,{1}},{4,{},false,false,false,{}}};
    return s;
}

scene::Instance& add(scene::Input& s,Coverage coverage,Vec3 lo,Vec3 hi)
{
    auto& o=s.objects.emplace_back();
    o.key={scene::index(s.objects.size()),2};
    o.type=1;
    o.enabled=true;
    o.low=lo;
    o.high=hi;
    auto& m=o.surfaces.emplace_back();
    m.coverage=coverage;
    m.family=scene::Family::pbr;
    m.base[3]=1;
    m.indices=m.vertices=3;
    return o;
}

Bindings bindAll(const scene::Frame& f)
{
    Bindings result;
    for (const auto& d:f.draws)
        result.emplace_back(Binding{f.scene.objects.at(d.object).key,d.face,layout,{0,3},3});
    return result;
}

void lists()
{
    auto s=sceneInput();
    auto& o=add(s,Coverage::solid,{0,0,0},{1,1,1});
    auto mask=o.surfaces.front();
    mask.coverage=Coverage::mask;
    o.surfaces.push_back(mask); // draws 0,1
    add(s,Coverage::solid,{},{ }).hidden=true;
    add(s,Coverage::blend,{0,2,1},{1,2,2});  // 2, above
    add(s,Coverage::blend,{0,3,-2},{1,3,-1}); // 3, below
    add(s,Coverage::blend,{0,2,-1},{1,2,1}); // 4, crosses
    add(s,Coverage::blend,{-8,4,3},{-7,4,3}).unknownBounds=true; // 5, cannot reject
    add(s,Coverage::blend,{0,2,2},{1,2,4}).casts=false; // 6, tie
    add(s,Coverage::blend,{-8,4,3},{-7,4,3}); // 7, rejected before binding
    add(s,Coverage::mask,{},{ }); // 8, missing
    add(s,Coverage::solid,{},{ }); // 9
    add(s,Coverage::unresolved,{},{ });
    add(s,Coverage::solid,{},{ }).hud=true;
    scene::Builder builder;
    const auto f=builder.publish(s);
    verify(f->draws.size()==11 && f->unresolved.size()==1 && f->draws[2].object==2);
    auto bindings=bindAll(*f);
    bindings[7].reset();
    bindings[8].reset();
    bindings[4]->layout.state=9;
    auto world=freeze(f,frameUse,bindings);
    const std::array<Plane,1> clip{{{1,0,0,0}}};
    Camera camera{0,clip,depth,water,false};
    auto main=compile(world,camera);
    verify(main.solid.draws==List{0,1,9} && main.pending==List{8} && main.culled==1);
    verify(main.solid.batches.size()==1 && main.solid.batches[0].count==3);
    verify(main.beforeWater.draws==List{5,3,4} && main.afterWater.draws==List{5,2,4,6});
    verify(main.afterWater.batches.size()==3 && main.afterWater.batches[0].count==2 &&
           main.afterWater.batches[1].first==2 && main.afterWater.batches[2].first==3);
    camera.below=true;
    const auto submerged=compile(world,camera);
    verify(submerged.afterWater.draws==main.beforeWater.draws && submerged.beforeWater.draws==main.afterWater.draws);
    camera.below=false;
    const List order{9,8,2,0,2,3,1,0,4,5,6};
    camera.alphaOrder=order;
    const auto sorted=compile(world,camera);
    verify(sorted.afterWater.draws==List{6,2,4,5} && sorted.beforeWater.draws==List{3,4,5});
    camera.alphaOrder=camera.alphaOrder.first(8);
    rejects([&]{compile(world,camera);});
    camera.view=1;
    camera.alphaOrder=order;
    rejects([&]{compile(world,camera);});
    camera.alphaOrder={};
    const auto shadow=compile(world,camera);
    verify(shadow.transmission.draws==List{2,3,4,5} && shadow.beforeWater.draws.empty() &&
           shadow.afterWater.draws.empty() && shadow.pending==List{8});
    camera.view=2;
    rejects([&]{compile(world,camera);});
    camera.view=3;
    verify(compile(world,camera).solid.draws.empty());
    camera.view=0;
    camera.water={};
    rejects([&]{compile(world,camera);});
    camera.water=water;
    camera.depth[0]=std::numeric_limits<double>::quiet_NaN();
    rejects([&]{compile(world,camera);});
    auto invalid=[&](auto mutate) {
        auto b=bindings;
        mutate(*b.front());
        rejects([&]{freeze(f,frameUse,b);});
    };
    invalid([](auto& b){++b.owner.generation;});
    invalid([](auto& b){++b.face;});
    invalid([](auto& b){++b.layout.atlas.epoch;});
    invalid([](auto& b){b.layout.indices.id=0;});
    invalid([](auto& b){b.layout.state=0;});
    invalid([](auto& b){b.range.first=UINT32_MAX-1;b.indexCount=UINT32_MAX;});
    invalid([](auto& b){--b.range.count;});
    rejects([&]{freeze(f,{7,0},bindings);});
    ++s.tick;
    ++s.objects[0].key.generation;
    const auto newer=builder.publish(std::move(s));
    rejects([&]{freeze(newer,frameUse,bindings);});
    verify(main.source->frame==f && main.source->bindings[0]->owner.generation==2);
}

void corners()
{
    // Exact integer-valued products make every strict outside case at
    // least one unit from zero, much larger than the rounding margin.
    std::mt19937 rng(0x7432a10u);
    auto sample=[&](unsigned range) { return int(rng()%(range*2+1))-int(range); };
    auto s=sceneInput();
    for (Index i=0;i<512;++i)
    {
        Vec3 lo{},hi{};
        for (Index k=0;k<3;++k)
        {
            lo[k]=float(sample(100));
            hi[k]=lo[k]+float(sample(12)+12);
        }
        add(s,Coverage::solid,lo,hi);
    }
    const auto f=scene::Builder{}.publish(std::move(s));
    const auto world=freeze(f,frameUse,bindAll(*f));
    unsigned tangent=0, passed=0;
    for (int pass=0;pass<64;++pass)
    {
        Planes planes{};
        for (auto& plane:planes)
        {
            plane={double(sample(5)),double(sample(5)),double(sample(5)),double(sample(150)+150)};
            if (!plane[0] && !plane[1] && !plane[2]) plane[2]=1;
        }
        List expected;
        for (Index i=0;i<f->scene.objects.size();++i)
        {
            const auto& o=f->scene.objects[i];
            bool inside=true;
            for (const auto& plane:planes)
            {
                double lo=1e9,hi=-1e9;
                for (unsigned bits=0;bits<8;++bits)
                {
                    double d=plane[3];
                    for (int k=0;k<3;++k) d+=plane[k]*((bits&(1u<<k)) ? o.high[k] : o.low[k]);
                    lo=std::min(lo,d);
                    hi=std::max(hi,d);
                }
                const auto range=extent(o,plane);
                verify(range.low<=lo && range.high>=hi && range.center==(lo+hi)*.5);
                inside &= hi>=0;
                tangent += hi==0;
            }
            if (inside) expected.push_back(i);
        }
        const auto w=compile(world,Camera{0,planes,depth,water,false});
        verify(w.solid.draws==expected && w.culled+expected.size()==512);
        passed+=unsigned(expected.size());
    }
    verify(tangent && passed && passed<32768);
    std::cout<<"PASS 32768 bounds, 196608 plane tests, "<<tangent<<" tangencies, "<<passed<<" admitted\n";
}
}

int main()
{
    indices();
    lists();
    corners();
}
