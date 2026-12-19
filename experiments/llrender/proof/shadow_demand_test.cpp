// SPDX-License-Identifier: GPL-3.0-or-later
#include "llshadowdemand.h"
#include <cassert>
#include <iostream>

using namespace llshadowdemand;
constexpr float id[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
// Neutral lateral planes isolate the new filter. Its actual composition
// with guarded raster frusta is exercised separately on the driver.
constexpr float flat[]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1};

int main()
{
    Meter meter;
    Face f(id,flat);
    f.meter=&meter;
    auto outside=[&](Vec p,Vec magnitude={20,20,20}){ return f.outside({p,p},magnitude); };
    assert(!outside({0,0,50}));
    f.configure({},{},5,5,1);
    assert(outside({3,4,3}) && !outside({3,4,0}));
    assert(!outside({0,0,5.1f}) && !outside({0,0,5.3f},{20000,0,0}));
    assert(!f.outside({{-20,-20,-20},{20,20,20}},{20,20,20}));
    f.configure({},{0,0,-12},2,15,1);
    assert(!outside({0,0,-11}) && outside({0,0,-14}));
    f.configure({},{},10,12,1);
    f.beam({0,0,-1},{1,0,0},{0,1,0},2,.5f);
    assert(outside({0,0,1}) && outside({0,2,-1}) && outside({-4,0,-1}));
    assert(!outside({0,0,-1}) && !outside({2,.5f,-1}));
    assert(!outside({0,.6f,-1}) && !outside({2.1f,0,-1}));
    assert(!f.outside({{-5,0,-1},{5,1,1}},{5,1,1}));
    f.beam({},{1,0,0},{0,1,0},2,.5f);
    assert(!outside({0,2,-1}));
    for (float invalid:{0.f,-1.f,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()})
    {
        f.configure({},{},invalid,10,1);
        assert(!outside({0,20,0}));
        f.configure({},{},3,invalid,1);
        assert(!outside({0,20,0}));
        f.configure({},{},3,10,invalid);
        assert(!outside({0,20,0}));
    }
    // Each ray terminates on the physical sphere, with worst-case normal
    // displacement and the entire filter plus bilinear support outwards.
    unsigned witnesses=0;
    for (float z:{0.f,3577.f})
    for (float radius:{.25f,3.f,10.f,30.f})
    for (float shift:{0.f,1.f,9.f})
    {
        Vec apex={4,2,z+shift},lamp={4,2,z};
        const float far=radius+shift;
        f.configure(lamp,apex,radius,far,1);
        const float pitch=2*far/512;
        const float r=radius+.025f+std::min(12*pitch,std::max(.045f,1.4f*pitch))+2.83f*pitch;
        for (int i=0;i<64;i++)
        for (int j=-16;j<=16;j++)
        {
            const float a=i*.09817477f,b=j*.09817477f;
            Vec target={4+r*std::cos(a)*std::cos(b),2+r*std::sin(a)*std::cos(b),z+r*std::sin(b)};
            for (int k=0;k<=16;k++)
            {
                Vec p{};
                for (int c=0;c<3;c++) p[c]=apex[c]+(target[c]-apex[c])*(k/16.f);
                assert(!outside(p,{50,50,z+50}));
                ++witnesses;
            }
        }
    }
    assert(meter.rangeBlocks==2 && meter.beamBlocks==3 && meter.beams==1);
    unsigned count=12;
    assert(join(4,count,16,6,meter) && count==18);
    assert(join(4,count,7,9,meter) && count==18);
    assert(join(4,count,19,6,meter) && count==21);
    for (unsigned next:{1u,5u,26u,28u}) assert(!join(4,count,next,3,meter));
    assert(!join(4,count,10,4,meter) && count==21);
    assert(meter.joins==3 && meter.duplicateTriangles==4);
    std::cout<<witnesses<<" reachable witnesses retained, range, beam, edge and command checks passed\n";
}
