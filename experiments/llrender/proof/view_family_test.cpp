// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/lamp_plan.h"
#include <array>
#include <bit>
#include <iostream>

using namespace render;
using namespace render::views;
using namespace render::output;

static void check(bool valid)
{
    if (!valid) throw std::runtime_error("view family invariant");
}

template<class F> void reject(F attempt)
{
    try { attempt(); }
    catch (const std::logic_error&) { return; }
    throw std::runtime_error("accepted invalid request");
}

static std::size_t locate(const Graph& g, const std::string& pass)
{
    for (std::size_t i=0;i<g.plan.size();++i)
        if (g.passes[g.plan[i].pass].name==pass) return i;
    return g.plan.size();
}

static unsigned schedules()
{
    const Word all=allow(Tap::world)|allow(Tap::display)|allow(Tap::hud)|allow(Tap::depth)|allow(Tap::pick);
    const std::array views={
        View{1,Family::main,all,all,true,2},
        View{2,Family::mirror,0,allow(Tap::probe)},
        View{3,Family::probe,allow(Tap::probe),allow(Tap::probe)},
        View{4,Family::preview,allow(Tap::preview),allow(Tap::preview)},
        View{5,Family::bake,allow(Tap::bake),allow(Tap::bake)},
        View{6,Family::map,allow(Tap::world),allow(Tap::world)},
        View{7,Family::tile,allow(Tap::world),allow(Tap::world)},
        View{8,Family::panorama,allow(Tap::world),allow(Tap::world)}};
    unsigned cases=0;
    for (auto mode:{Point::unshadowed,Point::dense,Point::virtualPages})
    for (bool tint:{false,true}) for (bool water:{false,true}) for (bool below:{false,true})
    for (bool dirty:{false,true})
    {
        auto cameras=views;
        cameras[0].underWater=below;
        cameras[1].underWater=!below;
        const auto g=declare(cameras,{mode,tint,water,dirty});
        const auto live=[&](auto n){return locate(g,n)<g.plan.size();};
        const bool ref=mode==Point::unshadowed && !tint;
        check(live("twoSlots")==ref && live("sheets")==tint && live("movingLamps")!=ref);
        check(live("fixedPages")== (dirty && mode==Point::virtualPages));
        check(live("fixedCube")== (dirty && mode==Point::dense));
        check(live("fixedProjectors")== (dirty && mode==Point::unshadowed && tint));
        check(live("publishFixed")== (dirty && !ref));
        if (live("publishFixed"))
        {
            const auto& publication=g.passes[g.plan[locate(g,"publishFixed")].pass];
            check(publication.reads.at(0).name=="priorPages" && publication.reads.at(1).name=="delta");
            check(locate(g,"publishFixed")<locate(g,"v1/lit"));
        }
        check(live("v1/water")==water && live("v2/linear")==water);
        if (water)
        {
            check(locate(g,"v2/linear")<locate(g,"v1/water"));
            const auto& far=g.passes[g.plan[locate(g,"v1/far")].pass];
            check(far.reads.back().name==(below?"v1/above":"v1/below"));
            const auto& reflected=g.passes[g.plan[locate(g,"v2/far")].pass];
            check(reflected.reads.back().name==(below?"v2/below":"v2/above"));
        }
        check(live("v3/linear") && !live("v3/hud") && !live("v4/display") &&
              live("v5/bake") && live("v6/map") && !live("v6/opaque") &&
              !live("v7/display") && !live("v8/pick"));
        check(locate(g,"present")+1==g.plan.size());
        for (const auto& step:g.plan)
        {
            const auto& p=g.passes[step.pass];
            if (p.name=="movingLamps")
                check(p.reads.size()==1 && p.reads.front().name=="proxy");
        }
        ++cases;
    }
    const auto one=[](View v){return declare(std::span(&v,1),{});};
    auto pick=one({12,Family::main,allow(Tap::pick),all});
    check(pick.plan.size()==2 && locate(pick,"v12/pick")==0);
    auto world=one({13,Family::main,allow(Tap::world),all});
    check(locate(world,"v13/hud")==world.plan.size() && locate(world,"v13/display")==world.plan.size());
    auto login=one({14,Family::login,0,all,true});
    check(login.plan.size()==3 && locate(login,"directional")==login.plan.size());
    reject([&]{ one({1,Family::bake,allow(Tap::hud),all}); });
    reject([&]{ one({1,Family::tile,allow(Tap::world),0}); });
    reject([&]{ one({1,Family::probe,allow(Tap::probe),allow(Tap::probe),false,1}); });
    reject([&]{ one({1,Family::main,0,all,true,2}); });
    reject([&]{ auto bad=views; bad[1].id=1; declare(bad,{}); });
    reject([&]{ auto bad=views; bad[1]={2,Family::main,0,all,true}; declare(bad,{}); });
    return cases;
}

struct Fake
{
    Id serial=0;
    Id epoch=7;
    int reads=0,retired=0;
    Id identity() const { return epoch; }
    void poll() {}
    Id completed() const { return serial; }
    bool consume(Readback t,std::span<float> out)
    {
        check(t.completion.serial<=serial);
        ++reads;
        for (std::size_t j=0;j<out.size();++j) out[j]=float(j);
        return true;
    }
    void retire(Handle h) { check(h.epoch==epoch); ++retired; }
};

static void outputs()
{
    constexpr Authority auth{7,8,1,1,42,1,allow(Tap::depth)};
    constexpr std::array exports={Source{{7,3},Tap::depth,4,3,1},Source{{7,4},Tap::depth,4,3,1}};
    constexpr Receipt target{7,5};
    constexpr Request crop{1,0,1,1,2,2,true};
    constexpr Request full{2,1,0,0,4,3,false};
    const std::array reqs={crop,full};
    const std::array packs={Packed{{target,{7,12}},{7,3},4,3,1},Packed{{target,{7,13}},{7,4},4,3,1}};
    Fake device;
    auto current=[&](Id){return auth;};
    int calls=0;
    auto deliver=[&](Result r){
        if (r.id==1) check(r.pixels==std::vector<float>({9,10,5,6}) && r.topDown);
        else check(r.id==2 && !r.topDown && r.pixels.size()==12 && r.pixels.back()==11);
        ++calls;
    };
    Batch batch(auth,target,exports,reqs,96);
    reject([&]{batch.poll(device,current,deliver);});
    reject([&]{auto a=packs; a[1].ticket=a[0].ticket; batch.attach(a);});
    reject([&]{auto a=packs; std::swap(a[0],a[1]); batch.attach(a);});
    reject([&]{auto a=packs; std::swap(a[0].width,a[0].height); batch.attach(a);});
    reject([&]{auto a=packs; for (auto& t:a) ++t.ticket.completion.serial; batch.attach(a);});
    reject([&]{auto a=packs; ++a[0].ticket.buffer.epoch; batch.attach(a);});
    batch.attach(packs);
    reject([&]{batch.attach(packs);});
    batch.poll(device,current,deliver);
    check(!device.reads && !calls && !batch.complete());
    device.serial=5;
    batch.poll(device,current,deliver);
    batch.poll(device,current,deliver);
    check(calls==2 && batch.complete());
    for (auto key:{&Authority::world,&Authority::surface,&Authority::policy,&Authority::recipient,
                   &Authority::generation,&Authority::device})
    {
        Batch old(auth,target,exports,reqs,96);
        old.attach(packs);
        auto now=auth;
        ++(now.*key);
        old.poll(device,[&](Id){return now;},deliver);
        check(old.complete() && calls==2 && device.reads==2);
    }
    check(device.retired==12);
    Batch cancelled(auth,target,exports,reqs,96);
    cancelled.attach(packs);
    unsigned n=0;
    cancelled.poll(device,[&](Id){return ++n==1?auth:Authority{};},deliver);
    check(device.reads==3 && calls==2 && device.retired==13);
    Batch lost(auth,target,exports,reqs,96);
    lost.attach(packs);
    device.epoch=8;
    reject([&]{lost.poll(device,current,deliver);});
    reject([&]{lost.abandonDestroyedEpoch(8);});
    lost.abandonDestroyedEpoch(7);
    lost.poll(device,current,deliver);
    check(lost.complete() && device.reads==3 && calls==2 && device.retired==13);
    reject([&]{Batch bad(auth,target,exports,reqs,95);});
    reject([&]{auto v=reqs; v[0].width=UINT32_MAX; Batch bad(auth,target,exports,v,96);});
    reject([&]{auto v=reqs; v[0].source=2; Batch bad(auth,target,exports,v,96);});
    reject([&]{auto v=exports; v[0].tap=Tap::display; Batch bad(auth,target,v,reqs,96);});
    reject([&]{auto v=exports; v[0].texture.epoch=42; Batch bad(auth,target,v,reqs,96);});
    reject([&]{auto v=exports; v[0].width=v[0].height=UINT32_MAX; Batch bad(auth,target,v,reqs,UINT64_MAX);});
    reject([&]{auto v=reqs; v[0].id=2; Batch bad(auth,target,exports,v,96);});
}

static void lampsTest()
{
    using namespace render::lamps;
    const std::array views={View{1,Family::main,0,allow(Tap::display),true}};
    std::vector<Demand> scene;
    Cache cache;
    for (Id i=1;i<=195;++i)
    {
        Demand d{{i,1},31,0};
        d.stamps.fill({1,1,1,0});
        scene.push_back(d);
    }
    Id tick=0,device=1,policy=1;
    const auto run=[&](unsigned expected,Mask fail=0){
        const auto frame=cache.begin(++tick,device,policy,scene);
        const auto graph=declare(views,frame.features({Point::virtualPages}));
        check((locate(graph,"fixedPages")<graph.plan.size())==(expected!=0));
        unsigned draws=0;
        std::vector<Mask> issued;
        for (auto& g:frame.lights())
        {
            draws+=std::popcount(g.redraw);
            issued.push_back(g.redraw);
        }
        check(draws==expected && (fail&issued.front())==fail);
        issued.front()&=~fail;
        const auto published=cache.finish(frame,issued);
        check(published.size()==issued.size()-bool(fail));
        if (fail) check(published.empty() || published.front()!=scene[0].key);
        reject([&]{cache.finish(frame,issued);});
    };
    run(975);
    for (auto& d:scene) d.moving=3;
    run(0);
    for (unsigned i=0;i<5;++i) for (auto& s:scene[i].stamps) ++s.projection;
    run(25);
    ++scene[0].stamps[4].opaque;
    run(1,16); // failed in-place write invalidates the entire light
    run(5);
    ++scene[0].stamps[2].tint;
    run(1);
    ++device;
    run(975);
    ++policy;
    run(975);
    cache.evict(scene[0].key);
    run(5);
    scene.resize(1);
    scene[0].faces=63;
    run(6,32);
    run(6);
    auto otherView=scene[0];
    otherView.moving=32;
    scene.push_back(otherView);
    const auto both=cache.begin(++tick,device,policy,scene);
    check(both.lights().size()==1 && both.lights()[0].request.moving==35 && !both.lights()[0].redraw);
    Cache other;
    auto foreign=other.begin(tick,device,policy,scene);
    const std::array<Mask,1> none{0},all{63};
    reject([&]{cache.begin(tick+1,device,policy,scene);});
    reject([&]{cache.evict(scene[0].key);});
    reject([&]{cache.finish(foreign,all);});
    reject([&]{cache.finish(both,all);});
    check(cache.finish(both,none).size()==1 && other.finish(foreign,all).size()==1);
    reject([&]{cache.begin(tick,device,policy,scene);});
    const auto malformed=[&]{reject([&]{cache.begin(tick+1,device,policy,scene);});};
    ++scene[1].key.generation;
    malformed();
    scene[1]=otherView;
    ++scene[1].stamps[1].opaque;
    malformed();
    scene.resize(1);
    scene[0].faces=0;
    malformed();
    scene[0].faces=63;
    scene[0].moving=64;
    malformed();
    scene[0].moving=1;
    ++scene[0].stamps[3].projection;
    malformed();
    --scene[0].stamps[3].projection;
    run(0);
}

int main()
{
    lampsTest();
    outputs();
    std::cout << schedules() << " feature combinations, 975/0/25 fixed faces, group repair, pick, world, login and delayed output checks passed\n";
}
