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
    d.model=0;
    require(!c.capture(0,d,bytes,elements));
    d.staticWorld=true;
    require(!c.capture(0,d,bytes.first(79),elements));
    require(!c.capture(0,d,bytes,std::span(elements).first(5)));
    d.rigged=true;
    require(!c.capture(0,d,bytes,elements));
    d.rigged=false;
    d.attached=true;
    require(!c.capture(0,d,bytes,elements));
    d.attached=false;
    d.actor=3;
    require(!c.capture(0,d,bytes,elements));
    d.actor=none;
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

void staticRanges()
{
    Inputs in;
    in.buffers={{5,6,1,2,true},{5,6,1,2,true},{5,6,1,4,false},{5,6,1,2,false}};
    in.matrices.resize(2); // equal by value, only the first belongs to a region
    Draw a=triangle();
    a.model=0;
    a.staticWorld=true;
    auto b=a;
    b.buffer=1;
    b.material.family=render::scene::Family::pbr;
    auto active=a;
    active.model=1;
    active.staticWorld=false;
    auto worn=a;
    worn.attached=true;
    auto mask=a;
    mask.material.mask=true;
    auto gltf=a;
    gltf.buffer=2;
    auto unreadable=a;
    unreadable.buffer=3;
    auto bad=a;
    bad.high=5;
    in.draws={active,a,a,worn,mask,b,gltf,b,unreadable,a,bad};
    in.compile();
    require(in.staticEligible==5 && in.staticBuffers==2 && in.staticSwitches==2);
    require(in.geometry.empty() && in.pending==render::scene::List{10} && in.solid.draws.size()==10);

    std::array<Vec4,5> first{},second{};
    first[2][0]=42;
    second[2][0]=-3;
    std::array<std::uint16_t,6> elements{0,1,1,4,2,3};
    const std::array<Mirror,4> sources{{{std::as_bytes(std::span(first)),elements},
                                       {std::as_bytes(std::span(second)),elements},{},{}}};
    in.captureGeometry(sources);
    require(in.geometry.size()==5);
    constexpr Index expected[]{1,2,5,7,9};
    for (unsigned i=0;i<in.geometry.size();++i)
    {
        const auto& range=in.geometry[i];
        require(range.draw==expected[i] && range.indices==std::vector<Index>{2,0,1});
        require(range.positions[0][0]==(in.draws[expected[i]].buffer ? -3.f : 42.f));
    }

    // Same buffer identities, counts and addresses. Publish fresh geometry
    // after edits and keep the already published display unchanged.
    first[2][0]=18;
    elements[5]=2;
    auto edited=in;
    edited.geometry.clear();
    edited.captureGeometry(sources);
    require(edited.geometry.front().positions[0][0]==18 && edited.geometry.front().indices[2]==0);
    require(in.geometry.front().positions[0][0]==42 && in.geometry.front().indices[2]==1);

    // A long run from one source must leave room for a different source.
    Inputs longRun;
    longRun.buffers=in.buffers;
    longRun.matrices=in.matrices;
    longRun.draws.assign(Canary::drawBudget+10,a);
    longRun.draws.push_back(b);
    longRun.captureGeometry(sources);
    longRun.compile();
    require(longRun.staticEligible==longRun.draws.size() && longRun.staticBuffers==2 &&
            longRun.staticSwitches==1 && longRun.geometry.size()==Canary::drawBudget);
    require(longRun.geometry.back().draw==Canary::drawBudget+10);
    for (Index i=0;i<Canary::drawBudget-1;++i) require(longRun.geometry[i].draw==i);
}

void capacity()
{
    std::vector<std::byte> bytes(sizeof(Vec4)*Canary::maxVertices);
    std::vector<std::uint16_t> elements(Canary::maxIndices);
    const std::array<Mirror,1> source{{{bytes,elements}}};
    for (bool largeVertexRange:{true,false})
    {
        Inputs in;
        in.buffers={{Canary::maxVertices,Canary::maxIndices,1,2,true}};
        in.matrices.resize(1);
        auto d=triangle();
        d.staticWorld=true;
        d.model=d.low=d.range.first=0;
        d.high=largeVertexRange ? Canary::maxVertices-1 : 2;
        d.range.count=largeVertexRange ? 3 : Canary::maxIndices;
        in.draws.assign(20,d);
        in.captureGeometry(source);
        in.compile();
        require(in.staticEligible==20 && in.geometry.size()==8);
        Index vertices=0,indices=0;
        for (const auto& range:in.geometry)
        {
            vertices+=Index(range.positions.size());
            indices+=Index(range.indices.size());
        }
        require(vertices<=Canary::vertexBudget && indices<=Canary::indexBudget);
        require(largeVertexRange ? vertices==Canary::vertexBudget : indices==Canary::indexBudget);
    }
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
    staticRanges();
    capacity();
    draws();
    lights();
    std::cout << "Live static ranges, sampling budgets, edits, pose readiness, material batches and lamp packets passed\n";
}
