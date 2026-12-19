// SPDX-License-Identifier: GPL-3.0-or-later
// Built by composite_work.py. Synthetic data, no viewer or GL resource.
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>
#include "llpointshadowgrid.h"
using U32=uint32_t;
using U64=uint64_t;
using LLUUID=U32;
using F64=double;
using LLVector3=std::array<float,3>;
struct LLGLTFMaterial
{
    enum Mode { ALPHA_MODE_OPAQUE, ALPHA_MODE_BLEND, ALPHA_MODE_MASK } mAlphaMode;
    float mAlphaCutoff;
};
using Box=llprojectorpool::Aabb;
#define LL_INFOS(name) std::cout
#define LL_WARNS_ONCE(name) std::cerr
#define LL_ENDL std::endl
#define LL_PROFILE_GPU_ZONE(name)
#include "caster.inc"

struct LLTimer { static double getTotalSeconds() { return 1.; } };
static float value=0;
void glProgramUniform1f(int,int,float v) { value=v; }
struct Test
{
    struct GPU
    {
        struct { float light[4]{},plane[4]{}; } data;
        bool draw(const std::vector<Batch>& b)
        {
            assert(data.light[2]==2.f && data.plane[0]<-.99f);
            assert(b.size()==2 && b[0].texture==0 && b[1].texture==27);
            assert(b[1].count==3 && b[1].first==39 && b[1].first==b[0].first+b[0].count);
            assert(b[0].count==39 || b[0].count==3);
            return true;
        }
        void upload(const std::vector<Vertex>& v,const std::vector<U32>& ix)
        {
            assert(v.size()==14 && ix.size()==42);
            for (U32 j=0;j<36;++j) assert(v.at(ix[j]).mode==3);
            for (U32 j=36;j<39;++j) assert(ix[j]==j-33);
            for (U32 j=39;j<42;++j) assert(ix[j]==j-39);
        }
    } gpu;
    Counters meter;
    std::vector<Candidate> people;
    std::vector<Vertex> vertices;
    std::vector<U32> indices;
    std::vector<Part> parts;
    std::vector<Batch> batches;
    LLVector3 origin{10,3,3577};
    float ground=3576;
    U32 frame=17;
    int program=0,height=0;
#include "submit.inc"
};

struct Tile
{
    bool placed=true,lowres=false,pending=false,holdsAvatar=false,volumeValid=true;
    U32 drawnFrame=15,layerFrame=17;
    llprojectorpool::CellGrid grid{6,1};
    struct { bool isPoint=true,valid=true; U32 width=544; } drawn;
    struct { U32 size=544; } rect;
    llprojectorpool::Pose drawnPose{},curPose{};
    llprojectorpool::Pyramid volume{};
};

static void demand(Test& t)
{
    Tile tiles[6];
    std::array<Tile*,6> faces{};
    const LLVector3 lamp{10,3,3579};
    for (U32 i=0;i<6;++i)
    {
        LLVector3 forward{},right{},up{};
        forward[i/2]=i%2 ? -1.f : 1.f;
        right[(i/2+1)%3]=1.f;
        up[(i/2+2)%3]=1.f;
        faces[i]=&tiles[i];
        tiles[i].volume=llprojectorpool::makePyramid(lamp.data(),forward.data(),right.data(),up.data(),
                                                     544.f/512,544.f/512,.05f,12.f);
    }
    // Exhaust the 18 bits of pending, caster occupancy and layer age.
    // Compare with the prior setupLight gate, independent of Gate values.
    U32 accepted=0;
    for (U32 mask=0;mask<(1u<<18);++mask)
    {
        bool old=true;
        for (U32 i=0;i<6;++i)
        {
            auto& r=tiles[i];
            r.pending=(mask>>i)&1u;
            r.holdsAvatar=(mask>>(6+i))&1u;
            r.layerFrame=t.frame-((mask>>(12+i))&1u);
            if (!r.volumeValid || !llpointgrid::readyForPose(r) ||
                llprojectorpool::poseChanged(r.drawnPose,r.curPose) ||
                llprojectorpool::poseChanged(tiles[0].drawnPose,r.drawnPose) ||
                (r.holdsAvatar && r.layerFrame!=t.frame)) old=false;
        }
        assert((cubeGate(faces,tiles[0],t.frame)==Gate::Ready)==old);
        accepted+=old;
    }
    assert(accepted==729); // three valid occupancy/age pairs per face
    for (auto& f:tiles) { f.pending=f.holdsAvatar=false; f.layerFrame=t.frame; }
    t.meter.candidates=U32(t.people.size());
    const auto request=[&](Gate expected,float height=3.f)
    {
        ++t.meter.pointDraws;
        assert(cubeGate(faces,tiles[0],t.frame)==expected);
        t.request(faces,tiles[0],height,12.f);
    };
    for (auto& f:tiles)
    {
        f.pending=true;
        request(Gate::PendingEmpty);
        f.holdsAvatar=true;
        request(Gate::PendingCaster);
        f.pending=false;
        f.layerFrame=16;
        request(Gate::Layer);
        f.layerFrame=17;
        f.volumeValid=false;
        request(Gate::Volume);
        f.volumeValid=true;
        f.drawn.width=512;
        request(Gate::Tile);
        f.drawn.width=544;
        f.curPose.pos[0]=.1f;
        request(Gate::Pose);
        f.curPose.pos[0]=0.f;
        f.holdsAvatar=false;
    }
    // Drawn poses agree with each tile's current pose but disagree across a seam.
    tiles[5].drawnPose.region=tiles[5].curPose.region=1;
    request(Gate::Pose);
    tiles[5].drawnPose.region=tiles[5].curPose.region=0;
    for (float height:{-.1f,.051f,12.f,12.5f}) request(Gate::Ready,height);
    assert(!t.meter.requested && t.meter.heightMiss==4);
    assert(std::none_of(t.people.begin(),t.people.end(),[](auto& c){ return c.needed; }));
    // A withdrawn or rejected light must not mark any of its casters.
    const auto visible=std::to_array(tiles);
    tiles[5].volume={};
    tiles[5].volume.bounds=t.people[2].box;
    assert(touches(faces,t.people[2].box));
    tiles[5].pending=true;
    request(Gate::PendingEmpty);
    tiles[5].pending=false;
    for (auto& f:tiles) f.volume.bounds={{100,100,100},{101,101,101}};
    request(Gate::Ready);
    assert(!t.meter.requested && t.meter.noCaster==1);
    std::copy(visible.begin(),visible.end(),tiles);
    tiles[5].holdsAvatar=true;
    request(Gate::Ready);
    assert(t.meter.requested==2 && t.people[0].needed && t.people[1].needed && !t.people[2].needed);
    // Camera-outside box and camera-inside fullscreen draws share one pose.
    for (U32 i=0;i<3;++i) request(Gate::Ready);
    assert(t.meter.requested==2 && t.meter.pendingEmpty==7 && t.meter.pendingCaster==6);
}

int main()
{
    using M=LLGLTFMaterial;
    assert(solid({M::ALPHA_MODE_OPAQUE,1.f}));
    assert(solid({M::ALPHA_MODE_MASK,0.f}));
    assert(!solid({M::ALPHA_MODE_BLEND,0.f}));
    assert(!solid({M::ALPHA_MODE_MASK,.5f}));
    Test t;
    t.vertices.resize(6);
    t.parts={{0,3,27,.5f,1,1},{3,3,0,.5f,1,0}};
    t.indices={0,1,2,3,4,5};
    // An incomplete caster is encountered first but appended last.
    t.people={{1,{{4,2,3575},{6,5,3579}},0,0,false,false},
              {2,{{9,1,3575},{12,5,3579}},0,2,true,false,true},
              {3,{{40,0,3575},{45,5,3578}},0,0,false,false}};
    demand(t);
    t.people.pop_back();
    t.guard(t.people[0]);
    t.pack();
    t.meter.frames=t.meter.planes=t.meter.posed=t.meter.incomplete=1;
    t.meter.ownPosed=1;
    t.meter.frameMs=40.;
    auto all=[](const Box&){return true;};
    t.publish({10,3,3579},12,all,false);
    assert(value==3);
    value=0;
    t.publish({5,3,3578},12,all,true);
    assert(value==0);
    t.publish({10,3,3579},12,[](const Box& b){return b.lo[0]>7;},true);
    assert(value==3);
    value=0;
    t.publish({10,3,3579},12,[](const Box& b){return b.lo[0]<7;},false);
    assert(value==0);
    t.publish({10,3,3575},12,all,false);
    assert(value==0);
    t.meter.hits[1]=1;
    t.meter.hits[2]=1;
    t.meter.hits[3]=2;
    t.meter.report();
}
