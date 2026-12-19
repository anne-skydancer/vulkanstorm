// SPDX-License-Identifier: GPL-3.0-or-later
// Compile with shadow_work.py --test. The timer functions are the viewer's
// implementation, exercised with instant and delayed timestamp delivery.
#include "llshadowcost.h"
#include <iostream>

using GLuint64 = uint64_t;
constexpr int GL_TIMESTAMP=1, GL_QUERY_RESULT_AVAILABLE=2, GL_QUERY_RESULT=3;
#define LL_INFOS(name) std::cout
#define LL_ENDL std::endl
namespace
{
std::map<unsigned,GLuint64> times;
unsigned nextId=0;
uint64_t clockNs=0;
bool ready=false;

void glGenQueries(unsigned count,unsigned* ids)
{
    while (count--) *ids++=++nextId;
}
void glDeleteQueries(unsigned count,unsigned* ids)
{
    while (count--) times.erase(*ids++);
}
void glQueryCounter(unsigned id,int type)
{
    assert(type==GL_TIMESTAMP && id!=0);
    times[id]=clockNs+=10000;
}
void glGetQueryObjectui64v(unsigned id,int field,GLuint64* value)
{
    assert(times.contains(id));
    if (field==GL_QUERY_RESULT_AVAILABLE) *value=ready;
    else
    {
        assert(field==GL_QUERY_RESULT && ready);
        *value=times.at(id);
    }
}
}
#include "shadow_meter.inc"

int main()
{
    using namespace llprojectorpool;
    using namespace llshadowcost;
    DirtyList list;
    const Aabb box{{-.1f,-.1f,-3.f},{.1f,.1f,-2.f}};
    list.push(box,Cause::Edit,DirtySource::Texture);
    list.push(box,Cause::Edit,DirtySource::Rebuild);
    assert(list.pending()==1);
    const float bulb[3]{}, x[3]{1,0,0}, up[3]{0,1,0}, z[3]{0,0,-1};
    ChangeIndex index;
    index.rebuild({{123,makePyramid(bulb,z,x,up,1,1,.05f,12)}});
    std::vector<Hit> hits;
    index.apply(list.swapForApply(),false,hits);
    assert(hits.size()==1 && hits[0].source==DirtySource::Texture && hits[0].key==123);
    index.apply({},true,hits);
    assert(hits.size()==1 && hits[0].source==DirtySource::Global);
    Meter meter;
    for (unsigned frame=0; frame<135; ++frame)
    {
        ready=frame<64 || frame>=128;
        meter.start();
        auto& t=meter.totals;
        ++t.boxes;
        ++t.hits;
        t.draw(Budget,Narrow,Cause::New,DirtySource::Unknown,false,.125);
        meter.stamp(Budget);
        meter.stamp(Burst);
        t.draw(Cube,Point,Cause::Lamp,DirtySource::Unknown,false,.25);
        meter.stamp(Cube);
        t.draw(Base,Wide,Cause::Edit,DirtySource::Texture,true,.5);
        meter.stamp(Base);
        t.draw(llshadowcost::Pose,Point,Cause::Avatar,DirtySource::Unknown,false,1.);
        meter.stamp(llshadowcost::Pose);
    }
    meter.flush(true);
    assert(times.empty());
    Totals t;
    t.timing({1,3,2,4,5,6});
    assert(t.missed==1 && t.timed==0);
}
