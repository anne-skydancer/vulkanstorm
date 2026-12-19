// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/newview/llshadowreceiver.h"
#include <cassert>
#include <iostream>

using namespace llprojectorpool;
using namespace llshadowreceiver;

struct Face
{
    uint32_t lamp, base;
    Request receiver;
};
using Faces = std::vector<std::pair<uint32_t,Face>>;

void pressure()
{
    Faces faces;
    // Thirty one pairs followed by one lamp at a three-face corner.
    for (uint32_t i=0; i<65; ++i)
        faces.push_back({i,{i/2 < 31 ? i/2 : 31,128,{}}});
    for (int step=0; step<4; ++step)
    {
        for (auto& [i,face]:faces)
            face.receiver.update(i<64 || step==1, .5*step);
        const bool busy = step==1 || step==2;
        assert(assign(faces,8192,1)==(busy ? 256u : 512u));
        std::vector<LayoutRequest> requests;
        for (auto& [i,face]:faces)
        {
            const auto n=width(face.base,1,face.receiver);
            assert(n==(i<62 ? 512u : busy ? 256u : i<64 ? 512u : 64u));
            requests.push_back({i,n,false,{},false});
        }
        const auto plan=planRepack(requests,8192);
        assert(plan.ok && plan.placed[62].size==plan.placed[63].size);
        if (busy) assert(plan.placed[63].size==plan.placed[64].size);
    }
}

int main()
{
    pressure();
    const float bulb[3]{0,0,3578}, x[3]{1,0,0}, up[3]{0,1,0}, z[3]{0,0,-1};
    const auto down = makePyramid(bulb,z,x,up,1,1,.05f,12);
    const auto right = makePyramid(bulb,x,z,up,1,1,.05f,12);
    const auto spot = makePyramid(bulb,z,x,up,.2f,.2f,.05f,12);
    // The box centre misses the side face. An arm crosses onto it.
    const Aabb avatar{{1.f,-.2f,3575.f},{1.6f,.2f,3576.5f}};
    assert(reaches(avatar,bulb,12,down,nullptr));
    assert(reaches(avatar,bulb,12,right,nullptr));
    assert(!reaches(avatar,bulb,1,right,nullptr));
    assert(!reaches(avatar,bulb,12,right,&spot));
    assert(reaches({{-.5f,-.5f,3575},{.5f,.5f,3577}},bulb,12,down,&spot));
    Request req;
    req.update(true,10.);
    assert(req.active && req.retained);
    req.update(false,10.99);
    assert(!req.active && req.retained);
    req.target = 512;
    for (unsigned base : {64u,128u,256u,512u,1024u,2048u})
        for (int level=0; level<=kMaxLevel; ++level)
            assert(width(base,level,req)==std::max(512u,levelSize(base,level)));
    req.update(false,11.);
    Faces expired={{0,{0,128,req}}};
    assert(!req.active && !req.retained && !assign(expired,8192,1) && width(128,1,expired[0].second.receiver)==64);
    assert(floorWidth(8192,0,0)==0 && floorWidth(8192,64,0)==512);
    assert(floorWidth(8192,65,0)==256 && floorWidth(8192,257,0)==128);
    assert(floorWidth(8192,1025,0)==0 && floorWidth(2048,1,2048*2048)==0);
    // A real buddy repack at each pressure, with mixed base requests,
    // a level change, and every affected face visiting the full box.
    unsigned plans=0;
    for (uint32_t atlas : {2048u,4096u,8192u})
    for (uint32_t count : {64u,250u,600u,1000u,3100u})
    for (uint32_t active=0; active<=count; active+=17)
    {
        std::vector<uint32_t> bases;
        for (uint32_t i=0; i<count; ++i) bases.push_back(64u << ((i*11)%6));
        LevelController level;
        level.update(bases,atlas,.03f,false);
        uint64_t area=0;
        for (auto base:bases)
        {
            auto n=levelSize(base,level.level());
            area+=n*n;
        }
        if (area>atlas*atlas) continue;
        const auto floor = floorWidth(atlas,active,area);
        uint64_t extra=0;
        Faces faces;
        for (uint32_t i=0; i<count; ++i)
        {
            faces.push_back({i,{i/6,bases[i],{}}});
            faces.back().second.receiver.update(i<active,1.);
        }
        assert(assign(faces,atlas,level.level())==floor);
        std::vector<LayoutRequest> requests;
        for (uint32_t i=0; i<count; ++i)
        {
            auto old=levelSize(bases[i],level.level());
            auto n=width(bases[i],level.level(),faces[i].second.receiver);
            assert(n>=old && (i<active ? n>=floor : n==old));
            extra+=n*n-old*old;
            requests.push_back({i,n,false,{},false});
        }
        assert(extra<=atlas*atlas/4 && extra+area<=atlas*atlas);
        const auto plan=planRepack(requests,atlas);
        assert(plan.ok && plan.placed.size()==count);
        ++plans;
    }
    std::cout << plans << " mixed atlas plans passed, including receiver seam, range, beam, hold and pressure checks\n";
}
