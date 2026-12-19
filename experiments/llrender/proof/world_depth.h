// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "world_fixture.h"
#include "../core/world_history.h"
#include <fstream>

namespace world_fixture
{
// Six independent opaque cards at 3 m, all outside both beauty masks.
// The card on +X uses the second texel of a streamed opacity map. At a
// constant light pose the other five faces must remain physically intact.
inline void checkDepth(gl46::Device& d,gl46::RasterQueue& queue,Handle shadow,Handle inspect)
{
    using namespace render::gl46;
    constexpr unsigned pitch=544, interior=512;
    constexpr unsigned axis[]={2,0,0,1,1,2};
    constexpr int sign[]={-1,1,-1,1,-1,1};
    const auto check=[](bool pass) { if (!pass) throw std::runtime_error("M4 retained depth"); };
    std::array<Params,6> params{};
    scene::Input s;
    s.world=true; s.width=s.height=interior; s.tick=1;
    s.views={{1,{},false,false,true,{1}},{2,{},false,false,true,{1}}};
    std::vector<Vertex> vertices;
    std::vector<unsigned> indices;
    for (unsigned j=0;j<6;++j)
    {
        const auto z=axis[j],x=(z+1)%3,y=(z+2)%3;
        auto& o=s.objects.emplace_back();
        o.key={j+1,1}; o.type=2; o.enabled=true;
        o.low[x]=o.low[y]=-.75f; o.high[x]=o.high[y]=.75f;
        o.low[z]=o.high[z]=3.f*sign[j];
        auto& m=o.surfaces.emplace_back();
        m.family=scene::Family::material; m.texture=8;
        m.vertices=4; m.indices=6; m.base={1,1,1,1}; m.cutoff=j==1?.5f:0.f;
        m.coverage=j==1?scene::Coverage::mask:scene::Coverage::solid;
        for (unsigned i=0;i<4;++i)
        {
            auto& v=vertices.emplace_back();
            v[z]=o.low[z]; v[x]=i&1?.75f:-.75f; v[y]=i&2?.75f:-.75f;
            v[8]=j==1?.75f:.25f; v[9]=.5f; v[15]=1;
        }
        world::append(indices,std::array{0u,1u,2u,2u,1u,3u},int(j*4),unsigned(vertices.size()));
        // Perspective, near 1 m and far 9 m. Use a 16-texel guard.
        auto& p=params[j];
        p[4][x]=p[5][y]=float(interior)/pitch;
        p[6][z]=1.25f*sign[j]; p[7][z]=float(sign[j]);
        p[16][1]=m.cutoff;
    }
    auto& lamp=s.objects.emplace_back();
    lamp.key={7,1}; lamp.type=1; lamp.enabled=true;
    lamp.lamp=scene::Lamp{false,true,true,{1,1,1},{},9,0,0};
    scene::Builder builder;
    builder.publish(s);
    RasterQueue::Table table;
    auto vertex=table["mesh"]=queue.immutable(std::as_bytes(std::span(vertices)));
    auto index=table["index"]=queue.immutable(std::as_bytes(std::span(indices)));
    std::array<world::Asset,6> assets{};
    const auto space=texture::Space::linear;
    for (unsigned j=0;j<6;++j)
        assets[j]={{j+1,1},{8,1},0,vertex,index,{j*6,6},36,1,space};

    texture::Stream textures(d.identity(),16);
    const auto upload=[&](unsigned revision, std::uint8_t alpha) {
        const texture::Request req{{8,1},revision,2,1,0,1,space};
        // The first texel changes too. Solid geometry must keep blocking
        // even at zero texture alpha, including when the light moves.
        const auto solid=std::uint8_t(revision==1?255:0);
        const std::array<std::uint8_t,8> bytes={255,255,255,solid,255,255,255,alpha};
        check(textures.request(req) && textures.accept(req,0,8,bytes));
        auto image=d.image({2,1,Format::rgba8});
        std::array<float,8> data{};
        const auto& row=textures.ready(req).front();
        std::transform(row.begin(),row.end(),data.begin(),[](auto n){return n/255.f;});
        queue.upload({image,data});
        check(textures.submit(req,image,d.nextReceipt()));
        return image;
    };
    const auto complete=[&](Receipt r) {
        d.wait(r);
        for (auto h:textures.complete(r)) d.retire(h);
    };
    // Place the first upload on the device timeline with a tiny probe.
    {
        const auto first=d.nextReceipt();
        table["mask"]=upload(1,255);
        const auto probe=table["init"]=d.image({2,1,Format::rgba32f,true});
        const Input sample{"mask",Access::sample};
        const std::array passes={Pass{"probe",{sample,sample,sample},{{"init",Write::color}}}};
        const std::array imports={Version{"mask",Write::texture}};
        const std::array roots={std::string{"probe"}};
        RasterPass p;
        p.program=inspect; p.constants=std::as_bytes(std::span(params[0]));
        queue.execute(passes,render::compile(passes,imports,roots),table,std::span(&p,1),{});
        complete(first);
        d.retire(probe);
        table.erase("init");
    }
    const std::array<std::string,2> roots={"inspect0","inspect1"};
    std::array<std::string,6> names;
    for (unsigned j=0;j<6;++j)
    {
        names[j]="depth"+std::to_string(j);
        table[names[j]]=d.image({pitch,pitch,Format::depth32f,true});
    }
    const std::array taps={table["out0"]=d.image({pitch,pitch,Format::rgba32f,true}),
                           table["out1"]=d.image({pitch,pitch,Format::rgba32f,true})};
    world::ShadowHistory history;
    lamps::Cache cache;
    light_work::Shadow desc{};
    desc.policy=desc.pose=1;
    desc.projection.nearDepth=1; desc.projection.farDepth=9;
    for (unsigned j=0;j<6;++j) desc.stamps[j]={1,1+j,1,0};
    constexpr unsigned expected[]={63,0,2,0,63,0,0,2,63};
    std::vector<float> pixels(pitch*pitch*4);
    std::size_t compared=0,covered=0;
    for (unsigned step=0;step<std::size(expected);++step)
    {
        if (step==1) upload(2,0);
        if (step==6) upload(3,255);
        // Keep supplied stamps unchanged. The history must detect both
        // image publication and real projection changes independently.
        const float dx=step>=4?.375f:0;
        desc.projection.apex[0]=dx;
        lamp.transform.position[0]=dx;
        s.views[1].eye[2]+=1;
        ++s.tick;
        const auto frame=builder.publish(s);
        const world::Plane depth{0,0,-1,0},water{0,1,0,0};
        std::array<world::Consumer,2> views{{
            {{0,{},depth,water,false},{11,0,{{6,desc}}}},
            {{1,{},depth,water,true},{12,1,{{6,desc}}}}
        }};
        const auto receipt=d.nextReceipt();
        auto family=world::prepare(frame,receipt,textures,assets,views);
        check(family && family->views[0].solid.draws.empty() && family->views[1].solid.draws.empty());
        const auto stats=history.update(*family);
        auto& plan=family->lights;
        check(plan.fixed.size()==1 && (expected[step] || stats.overlapTests==0));
        const auto pending=cache.begin(s.tick,receipt.epoch,1,plan.demands.at(1));
        const auto& group=pending.lights().front();
        check(group.redraw==expected[step]);
        const auto casters=plan.fixedCasters(1,group);
        check(casters.size()==unsigned(std::popcount(group.redraw)));
        table["mask"]=family->textures.at(1)->image;
        std::vector<Version> imports={{"mesh",Write::buffer},{"index",Write::buffer},{"mask",Write::texture}};
        std::vector<Pass> passes;
        std::vector<RasterPass> commands;
        for (unsigned j=0;j<6;++j)
        {
            if (!(group.redraw&(1u<<j)))
            {
                imports.push_back({names[j],Write::texture});
                continue;
            }
            auto& p=params[j];
            for (int k=4;k<=7;++k) p[k][3]=(k==6?-2.25f:0.f)-p[k][0]*dx;
            passes.push_back({names[j],{{"mesh",Access::vertex},{"index",Access::index},
                                        {"mask",Access::sample}},{{names[j],Write::depth}}});
            auto& cmd=commands.emplace_back();
            cmd.program=shadow; cmd.constants=std::as_bytes(std::span(p));
            for (const auto& c:casters) if (c.faces&(1u<<j))
            {
                const auto& b=*family->source->bindings[c.draw];
                check(b.layout.atlas==table.at("mask") && b.owner.slot==j+1);
                cmd.draws.push_back({b.range.first,b.range.count});
            }
            check(cmd.draws.size()==1);
            if (step==7) cmd.draws.clear(); // damage the in-place face, suppress publication
        }
        for (unsigned j=0;j<2;++j)
        {
            const unsigned k=3*j;
            passes.push_back({roots[j],{{names[k],Access::sample},{names[k+1],Access::sample},
                              {names[k+2],Access::sample}},{{"out"+std::to_string(j),Write::color}}});
            auto& cmd=commands.emplace_back();
            cmd.program=inspect; cmd.constants=std::as_bytes(std::span(params[0]));
        }
        const auto packs=queue.execute(passes,render::compile(passes,imports,roots),table,commands,taps);
        complete(receipt);
        // A failed in-place write is visible only to this diagnostic. The
        // next family must restore all six before exposing the lamp again.
        check(cache.finish(pending,std::array{step==7?0u:group.redraw}).empty()==(step==7));
        const bool transparent=step>=2 && step<=7; // includes the failed diagnostic
        for (unsigned pair=0;pair<2;++pair)
        {
            check(d.consume(packs.at(pair).ticket,pixels));
            for (unsigned j=3*pair;j<3*(pair+1);++j)
            {
                const auto z=axis[j],x=(z+1)%3,y=(z+2)%3;
                const double distance=3.-sign[j]*desc.projection.apex[z];
                for (unsigned b=0;b<pitch;++b)
                    for (unsigned a=0;a<pitch;++a)
                    {
                        const double u=desc.projection.apex[x]+distance*(a+.5-pitch*.5)/(interior*.5);
                        const double v=desc.projection.apex[y]+distance*(b+.5-pitch*.5)/(interior*.5);
                        const bool hit=std::abs(u)<.75 && std::abs(v)<.75 && !(j==1 && transparent);
                        const double want=hit?1.125*(1.-1./distance):1.;
                        const float got=pixels[4*(b*pitch+a)+j%3];
                        check(std::abs(want-got)<=2.e-7);
                        ++compared;
                        covered+=hit;
                    }
            }
        }
    }
    check(textures.evict({8,1}));
    for (auto h:textures.complete({d.identity(),d.completed()})) d.retire(h);
    check(!textures.bytes());
    table.erase("mask");
    for (auto& entry:table) d.retire(entry.second);
    std::ofstream report("world-depth.txt");
    report<<compared<<' '<<covered;
    for (auto mask:expected) report<<' '<<mask;
    report<<'\n';
}
}
