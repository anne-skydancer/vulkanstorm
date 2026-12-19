// SPDX-License-Identifier: GPL-3.0-or-later
#include "llshadowranges.h"
#include <cassert>
#include <iostream>

using namespace llshadowranges;
using Matrix = std::array<float,16>;
using Spans = std::vector<std::pair<unsigned,unsigned>>;
constexpr Matrix id{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};

int main()
{
    const Face face(id.data(),id.data());
    Pool pool;
    pool.begin();
    std::array<float,24> skin{1,0,0,0, 0,1,0,0, 0,0,1,0,
                             1,0,0,-12, 0,1,0,0, 0,0,1,0};
    std::array<float,12> xyz{3,0,0,0, 0,0,0,0, 3,0,0,0};
    std::array<float,12> weights{.5f,0,0,0, .5f,0,0,0, .85f,1.15f,0,0};
    std::vector<std::uint16_t> idx(3+4*block+3,0);
    const auto select=[&](std::uint64_t token,unsigned count,const Face& view,const float* palette) {
        Spans spans;
        pool.select(token,3,count,3,xyz.data(),weights.data(),idx.data(),palette,2,view,
                    [&](unsigned i,unsigned n){ spans.emplace_back(i,n); });
        return spans;
    };
    const Spans all{{3,3}};
    assert(select(1,3,face,skin.data()).empty());
    assert(select(1,3,face,skin.data()).empty());
    assert(pool.meter.hits==1 && pool.meter.poses==1);
    auto translated=id;
    translated[12]=-3;
    assert(select(1,3,Face(translated.data(),id.data()),skin.data())==all);
    auto other=skin;
    other[3]=-3;
    assert(select(1,3,face,other.data())==all);
    // New pose at the same memory address. Seeing the old pose loses a caster.
    other[3]=0;
    pool.begin();
    assert(select(1,3,face,other.data()).empty());
    assert(pool.meter.builds==1 && pool.meter.poses==3);
    idx[3]=2; // The smaller influence crosses the plane. Never threshold it.
    assert(select(2,3,face,skin.data())==all);
    idx[3]=0;
    idx[3+block]=idx[3+2*block]=idx[3+4*block]=1;
    const Spans partial{{3+block,2*block},{3+4*block,3}};
    assert(select(3,4*block+3,face,skin.data())==partial);
    assert(pool.meter.fallback==0);
    // Exact seam, guard-only, far outside and opposite-side vertices.
    xyz[0]=1.f;
    assert(select(4,3,face,skin.data())==all);
    auto guard=id;
    guard[0]=512.f/544.f;
    xyz[0]=1.05f;
    assert(select(5,3,face,skin.data()).empty());
    assert(select(5,3,Face(id.data(),guard.data()),skin.data())==all);
    xyz[0]=-2.f;
    assert(select(6,3,face,skin.data()).empty());
    idx[4]=1;
    assert(select(7,3,face,skin.data())==all);
    idx[4]=0;
    const float nan=std::numeric_limits<float>::quiet_NaN();
    guard[0]=nan;
    assert(select(8,3,Face(id.data(),guard.data()),skin.data())==all);
    assert(select(0,3,face,skin.data())==all);
    assert(select(8,3,face,nullptr)==all);
    idx[4]=3;
    assert(select(9,3,face,skin.data())==all);
    idx[4]=0;
    weights[0]=0;
    assert(select(10,3,face,skin.data())==all);
    weights[0]=2.5f;
    assert(select(11,3,face,skin.data())==all);
    weights[0]=nan;
    assert(select(12,3,face,skin.data())==all);
    weights[0]=.5f;
    skin[3]=nan;
    assert(select(13,3,face,skin.data())==all);
    assert(pool.meter.fallback==7);

    // Cancellation in both the world-space skin and the plane coefficient.
    // Using abs(world) alone incorrectly discards this edge triangle.
    constexpr float c=.66436386f,s=.74740934f;
    const Matrix view{c,0,s,0, 0,1,0,0, -s,0,c,0, 0,0,0,1};
    const Matrix proj{1.125f,0,0,0, 0,1.125f,0,0, 0,0,-1.01f,-1, 0,0,-.1f,0};
    skin[3]=-2744;
    xyz={2743.89f,-.01f,.00004f,0, 2743.89f,.01f,.00004f,0, 2743.89f,0,.002f,0};
    weights[8]=.5f; weights[9]=0;
    idx[4]=1; idx[5]=2;
    assert(select(14,3,Face(view.data(),proj.data()),skin.data())==all);
    assert(pool.meter.fallback==7);
    // Two vertices alias the same small lookup slot. Retain the one that
    // crosses into view, and clear the slots between consecutive groups.
    std::array<float,257*4> points{},influences{};
    points[0]=3;
    influences[0]=influences[256*4]=.5f;
    idx.assign(block*2,0);
    idx[2]=idx[block+1]=256;
    unsigned emitted=0;
    pool.select(15,0,2*block,257,points.data(),influences.data(),idx.data(),id.data(),1,face,
                [&](unsigned offset,unsigned count){ assert(!offset); emitted+=count; });
    assert(emitted==2*block && pool.meter.fallback==7);
    std::cout << "Range order, seam, weak weights, edits, pose changes, malformed input and cancellation passed\n";
}
