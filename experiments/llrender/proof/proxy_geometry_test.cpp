// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -O2 -Wall -Wextra -I../../../indra/newview proxy_geometry_test.cpp -o "$env:TEMP/proxy_geometry_test.exe"
#ifdef LLPROXY_VIEWER_SYNTAX
#include "llproxygeometry.h"
#else
#define LLPROXY_GEOMETRY_FIXTURE
#include "llproxygeometry.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <set>

namespace
{
using namespace llproxy;
struct Influence
{
    unsigned joints[4]={1,2,0,0};
    float weights[4]={.25f,.75000012f,0,0};
};

void checkTopology()
{
    Indices out;
    Selection::shell(out,35);
    assert(out.size()==3*Selection::triangles);
    std::set<std::pair<Index,Index>> edges;
    for (size_t i=0;i<out.size();++i)
    {
        const auto next=i%3==2 ? i-2 : i+1;
        assert(out[i]>=35 && out[i]<35+Selection::points && out[i]!=out[next]);
        assert(edges.emplace(out[i],out[next]).second);
    }
    for (auto [a,b]:edges) assert(edges.count({b,a})==1);
}

void checkSampling()
{
    Selection a,b;
    unsigned reads=0;
    const auto sample=[&](Index j,std::uint16_t& i,Point& p) {
        ++reads;
        i=std::uint16_t(j);
        p={float(i%31),float((i/31)%31),float(i/961)};
        return true;
    };
    assert(a.build(393216,65536,sample) && reads==192);
    assert(b.build(393216,65536,sample) && reads==384);
    assert(a.patches==4 && a.patches==b.patches && a.ids==b.ids);
    Positions positions;
    Indices indices;
    float palette[3][16]{};
    for (auto& m:palette)
    {
        m[0]=m[5]=m[10]=m[15]=1;
        m[14]=3576.f;
    }
    palette[1][12]=1.f;
    const auto pose=[&](Index i,Point& p) {
        const float local[3]={float(i),0.f,.25f};
        return skin(local,Influence{},[&](Index j){return palette[j];},p);
    };
    for (unsigned avatar=0;avatar<128;++avatar)
    {
        palette[2][13]=float(avatar);
        auto base=positions.size(), first=indices.size();
        assert(a.emit(positions,indices,pose));
        assert(indices.size()-first==4*Selection::triangles*3);
        assert(positions.size()-base==4*Selection::points);
        for (auto j=base;j<positions.size();++j)
        {
            assert(positions[j][2]==3576.25f);
            assert(std::abs(positions[j][1]-.75f*float(avatar))<1.e-5f);
        }
        for (auto j=first;j<indices.size();++j)
            assert(indices[j]>=base && indices[j]<positions.size());
    }
    const auto before=positions.size(), first=indices.size();
    int calls=0;
    assert(!a.emit(positions,indices,[&](Index j,Point& p){return ++calls<12 && pose(j,p);}));
    assert(positions.size()==before && indices.size()==first);
    palette[2][12]=std::numeric_limits<float>::quiet_NaN();
    assert(!a.emit(positions,indices,pose));
    assert(positions.size()==before && indices.size()==first);
    assert(!a.build(1,3,sample) && !a.build(3,65537,sample));
    assert(!a.build(3,2,sample) && !a.emit(positions,indices,pose));
    assert(a.build(3,3,sample) && a.patches==1);
}
}

int main()
{
    checkTopology();
    checkSampling();
    std::cout<<"Proxy shells passed: 128 current poses, four patches, closed winding, high Z, bad streams.\n";
}
#endif
