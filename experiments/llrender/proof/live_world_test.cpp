// SPDX-License-Identifier: GPL-3.0-or-later
#include "../adapters/live_world.h"
#include <iostream>

namespace
{
using namespace render::live;
using render::scene::require;

Draw triangle()
{
    Draw d;
    d.pass=5;
    d.buffer=0;
    d.low=2;
    d.high=4;
    d.range={3,3};
    return d;
}

void payload()
{
    auto d=triangle();
    std::array<Vec4,5> vertices{{{0,0,0,0},{0,0,0,0},{-1,2,-3,99},{4,-5,6,42},{7,8,9,3}}};
    std::array<std::uint16_t,6> elements{0,1,1,4,2,3};
    const auto bytes=std::as_bytes(std::span(vertices));
    Canary c;
    require(!c.capture(0,d,bytes.first(79),elements));
    require(!c.capture(0,d,bytes,std::span(elements).first(5)));
    d.rigged=true;
    require(!c.capture(0,d,bytes,elements));
    d.rigged=false;
    d.material.mask=true;
    require(!c.capture(0,d,bytes,elements));
    d.material.mask=false;
    elements[5]=1;
    require(!c.capture(0,d,bytes,elements));
    elements[5]=5;
    require(!c.capture(0,d,bytes,elements));
    elements[5]=3;
    vertices[2][1]=std::numeric_limits<float>::infinity();
    require(!c.capture(0,d,bytes,elements));
    vertices[2][1]=2;
    require(c.capture(7,d,bytes,elements));
    require(!c.capture(8,d,bytes,elements));
    vertices={};
    elements={};
    require(c.draw==7 && c.positions==std::vector<Vec4>{{-1,2,-3,1},{4,-5,6,1},{7,8,9,1}} &&
            c.indices==std::vector<Index>{2,0,1});
    std::vector<std::byte> large((Canary::maxVertices+1)*16);
    std::vector<std::uint16_t> indices(Canary::maxIndices+3);
    Canary bounded;
    d.low=0;
    d.high=Canary::maxVertices;
    d.range={0,Canary::maxIndices};
    require(!bounded.capture(0,d,large,indices));
    --d.high;
    d.range.count+=3;
    require(!bounded.capture(0,d,large,indices));
    d.range.count-=3;
    require(bounded.capture(0,d,large,indices));
}

void draws()
{
    Inputs in;
    in.frame=17;
    in.display=91;
    in.buffers.push_back({5,6,1});
    in.textures.resize(2);
    in.textureSlots={0,1,1,0};
    Draw a=triangle();
    a.indexedTextures={0,2};
    in.buffers[0].indexBytes=3;
    require(!in.ready(a));
    in.buffers[0].indexBytes=2;
    in.textureSlots[0]=2;
    require(!in.ready(a));
    in.textureSlots[0]=0;
    a.material.matrices[0]=0;
    require(!in.ready(a));
    a.material.matrices[0]=none;
    Draw b=a;
    b.indexedTextures={2,2};
    Draw invalid=a;
    invalid.range={UINT32_MAX,3};
    Draw rig=a;
    rig.actor=9;
    rig.rigged=rig.attached=true;
    rig.material.family=render::scene::Family::material;
    rig.material.program=16;
    require(!in.ready(rig));
    rig.pose=0;
    in.poses={{9,93,16,{0,12}}};
    in.palette.resize(12);
    require(!in.ready(rig));
    ++in.poses[0].frame;
    require(in.ready(rig));
    Draw wrongActor=rig;
    ++wrongActor.actor;
    require(!in.ready(wrongActor));
    Draw wrongProgram=rig;
    wrongProgram.material.program=0;
    require(!in.ready(wrongProgram));
    wrongProgram.material.program=17;
    require(!in.ready(wrongProgram));
    Draw masked=a;
    masked.material.family=render::scene::Family::pbr;
    masked.material.mask=true;
    masked.material.cutoff=.5f;
    Draw different=masked;
    different.material.uv[2][4]=.2f;
    in.draws={a,a,b,invalid,b,rig,wrongActor,wrongProgram,masked,different};
    in.compile();
    require(in.pending==render::scene::List{3,6,7});
    require(in.solid.draws==render::scene::List{0,1,2,4,5,8,9});
    require(in.solid.batches.size()==6 && in.solid.batches[0].count==2);
}

void lights()
{
    Inputs in;
    Light point;
    point.projection.farDepth=12;
    Light narrow=point;
    narrow.path=Path::spotBox;
    narrow.cookie=1;
    Light wide=narrow;
    wide.path=Path::spotScreen;
    wide.projection.tanX=1.2;
    Light wider=wide;
    wider.projection.tanY=1.4;
    wider.cookie=2;
    in.lights={point,narrow,wide,wider,point,point,point,point,point,point,point,point};
    in.compile();
    require(in.lights[0].faces==63 && in.lights[1].faces==1 && in.lights[2].faces==7 && in.lights[3].faces==31);
    require(in.packets.size()==3);
    require(in.packets[0].range==render::world::Range{0,3} && in.packets[0].cookie==1);
    require(in.packets[1].range==render::world::Range{3,8} && in.packets[1].cookie==2);
    require(in.packets[2].range==render::world::Range{11,1} && in.packets[2].cookie==none);
}
}

int main()
{
    payload();
    draws();
    lights();
    std::cout << "Live world payload, ranges, pose readiness, material batches, projector layouts and lamp packets passed\n";
}
