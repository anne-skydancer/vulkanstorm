// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -Wall -Wextra -Werror -O2 world_extract_test.cpp -o world_extract_test
#include "../adapters/world_extract.h"
#include "../core/world_submission.h"
#include <iostream>
#include <string>

namespace
{
using namespace render;
namespace x=render_extract;
#define verify(...) do { if (!(__VA_ARGS__)) throw std::runtime_error("M4 extraction line "+std::to_string(__LINE__)); } while (false)

x::Face face(unsigned family,unsigned alpha,unsigned flags)
{
    x::Face m;
    m.family=family;
    m.alpha=alpha;
    m.flags=flags;
    m.vertices=m.indices=3;
    m.texture=9;
    return m;
}

void run(bool rigged)
{
    x::Sample sample;
    sample.tick=sample.world=1;
    sample.width=sample.height=256;
    sample.views.resize(2);
    for (auto& v:sample.views) v.mask={4};
    sample.views[1].flags=2;
    auto& o=sample.objects.emplace_back();
    o.key={1,1};
    o.type=4;
    o.flags=x::Enabled;
    if (rigged)
    {
        o.flags|=x::Avatar;
        o.pose={{0,-1,{}}};
    }
    o.faces={face(2,3,5),face(2,1,4),face(2,2,0),face(2,0,0)};
    o.faces[1].base[3]=.4f;
    const auto census=scene::Builder{}.publish(adapters::fromSample(sample));
    verify(census->unresolved.size()==1 && census->unresolved[0].face==0);
    scene::Builder builder;
    auto frame=builder.publish(adapters::fromWorldSample(sample));
    verify(o.faces[0].alpha==3 && frame->unresolved.empty() && frame->draws.size()==4);
    const auto& surfaces=frame->scene.objects.at(0).surfaces;
    verify(surfaces[0].fullbright && surfaces[0].emissiveAlpha && surfaces[1].emissiveAlpha);
    verify(frame->draws[0].coverage==scene::Coverage::solid);
    verify(frame->draws[1].coverage==scene::Coverage::blend);
    for (unsigned v:{0,1})
    {
        verify(frame->view(v).visible==scene::List{0,2,3});
        verify(frame->view(v).allAlpha==scene::List{1});
    }
    world::Asset asset{};
    asset.state=1;
    constexpr unsigned modes[]={3,1,2,0};
    for (const auto& d:frame->draws)
        for (unsigned maps=0;maps<4;++maps)
        {
            asset.specular=bool(maps&1);
            asset.normal=bool(maps&2);
            const auto code=world::variant(surfaces.at(d.face),d,asset)&31;
            verify(code==modes[d.face]+4*maps+(rigged?16u:0u));
        }

    // Unknown/default legacy materials share the numeric value 3. Neither
    // fullbright alone nor a bit on a different material family resolves it.
    sample.tick=2;
    o.faces={face(2,3,0),face(2,3,1),face(1,3,4),face(3,3,4),face(0,3,4)};
    auto blocked=builder.publish(adapters::fromWorldSample(sample));
    verify(blocked->unresolved.size()==5 && blocked->draws.empty());
    verify(frame->unresolved.empty() && frame->draws.size()==4);
}
}

int main()
{
    run(false);
    run(true);
    std::cout<<"PASS M4 emissive coverage, blend override, unresolved controls and 32 program indices\n";
}
