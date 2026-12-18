// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/newview/render_extract/mesh_order.h"
#include <iostream>
#include <random>

using namespace render_extract;

namespace
{
struct Work { const Object* o; Key control; };
constexpr Real3 eye{0,0,3576};

Object sample(Word id,float pivot,float low,float high,bool visible=false)
{
    Object o;
    o.key={id,1};
    o.flags=Enabled;
    o.visibleStamp=visible ? 1u : 0u;
    o.trs.position={pivot,0,eye[2]};
    o.low={low,-1,eye[2]-1};
    o.high={high,1,eye[2]+1};
    return o;
}

void check(bool good,const char* why)
{
    if (!good) throw std::logic_error(why);
}

void exercise()
{
    std::vector<Object> scene;
    scene.push_back(sample(1,2,1,3,true));       // visible, near
    scene.push_back(sample(2,20,.25f,40,true));  // visible floor, far pivot
    scene.push_back(sample(3,3,2,4));            // nearby, off camera
    scene.push_back(sample(4,110,0,120,true));   // stale bounds
    scene.back().flags|=BoundsUnknown;
    scene.push_back(sample(5,120,0,-1,true));    // reversed bounds
    scene.push_back(sample(6,130,0,130,true));
    scene.back().low[1]=std::numeric_limits<float>::quiet_NaN();
    scene.push_back(sample(7,4,0,200));          // closest of many bridge children
    for (Word i=100;i<2100;++i)
    {
        scene.push_back(sample(i,100,0,200,true));
        scene.push_back(sample(i+2000,45,43,47,true));
    }

    scene.push_back(sample(20,50,48,52));
    scene.back().flags|=Avatar|Control;
    scene.back().key.generation=3;
    scene.push_back(sample(11,60,58,62));        // rigid member
    scene.push_back(sample(12,5,4,6));           // skin promotes the whole linkset
    scene.back().flags|=Rigged;
    scene.back().skeleton={20,3};
    scene.push_back(sample(13,200,199,201,true));
    scene.back().skeleton={20,2};                // stale generation
    scene.push_back(sample(30,25,24,26));
    scene.back().flags|=Avatar|Control;
    scene.push_back(sample(31,26,25,27,true));   // visible member, controller in range
    scene.back().skeleton={30,1};
    scene.push_back(sample(40,1,1,2,true));      // ordinary avatar
    scene.back().flags|=Avatar;
    scene.push_back(sample(41,210,200,220));
    scene.back().skeleton={40,1};

    std::vector<Work> work;
    orderMeshes(work,eye);
    for (const auto& o:scene)
        work.push_back({&o,o.key.slot==11 ? Key{20,3} : Key{}});
    std::mt19937 engine(456);
    std::vector<Word> reference;
    const std::vector<Word> first{20,11,12,2,40,1,30,31,3,7};
    for (int n=0;n<16;++n)
    {
        std::shuffle(work.begin(),work.end(),engine);
        orderMeshes(work,eye);
        std::vector<Word> ids;
        for (const auto& job:work) ids.push_back(job.o->key.slot);
        check(ids.size()==scene.size() && std::equal(first.begin(),first.end(),ids.begin()),
              "priority, coverage or controller order");
        if (reference.empty())
        {
            reference=ids;
            std::sort(ids.begin(),ids.end());
            check(std::adjacent_find(ids.begin(),ids.end())==ids.end(),"duplicate job");
        }
        else check(ids==reference,"order changed under permutation");
    }
    check(scene[3].flags==(Enabled|BoundsUnknown),"mutated census");
    for (bool badEye:{false,true})
    {
        Real3 camera=eye;
        (badEye ? camera[0] : scene[0].trs.position[0])=std::numeric_limits<float>::infinity();
        bool rejected=false;
        try { orderMeshes(work,camera); }
        catch (const std::domain_error&) { rejected=true; }
        check(rejected,"nonfinite sort input accepted");
        scene[0].trs.position[0]=2;
    }
}
}

int main()
{
    exercise();
    std::cout << "PASS mesh priority, controller generations, shared bounds, 16 input orders\n";
}
