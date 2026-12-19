// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -Wall -Wextra -Werror -O2 light_work_test.cpp -o light_work_test
// Optional arguments are M1LT v1 layouts.bin files. No viewer or GPU.
#include "../core/light_work.h"
#include <fstream>
#include <iostream>
#include <random>

namespace w=render::light_work;
namespace s=render::scene;
namespace l=render::lamps;
using w::Index;
using w::Mask;
static void check(bool ok,int line)
{
    if (!ok) throw std::runtime_error("light work mismatch at "+std::to_string(line));
}
#define CHECK(...) check((__VA_ARGS__),__LINE__)
template<class Fn> void reject(Fn fn)
{
    try { fn(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("unexpected light admission");
}

static s::Input input()
{
    s::Input f;
    f.world=true; f.tick=1; f.width=1280; f.height=720;
    // Neither eye admits the caster type in its beauty mask.
    f.views={{0,{0,5,0},false,false,false,{4}},{8,{0,-5,0},false,false,true,{4}}};
    return f;
}
static s::Instance lamp(Index key,bool spot)
{
    s::Instance o;
    o.key={key,1}; o.enabled=true; o.type=4;
    o.lamp=s::Lamp{spot,true,true,{1,1,1},{1,0,0},20,1,19};
    return o;
}
static w::Shadow shadow(double x,double y)
{
    w::Shadow a{};
    a.policy=3; a.pose=1; a.projection.farDepth=30;
    a.projection.tanX=x; a.projection.tanY=y;
    for (unsigned i=0;i<6;++i) a.stamps[i]={1,100+i,1,1};
    return a;
}
static s::Instance box(Index key,s::Vec3 lo,s::Vec3 hi)
{
    s::Instance o;
    o.key={key,1}; o.type=9; o.enabled=true; o.low=lo; o.high=hi;
    s::Surface m{};
    m.family=s::Family::pbr; m.vertices=m.indices=3; m.base[3]=1;
    for (auto c:{s::Coverage::solid,s::Coverage::blend,s::Coverage::mask})
    {
        m.coverage=c;
        o.surfaces.push_back(m);
    }
    return o;
}

// Independent reference: transform each corner into light space, then
// test whether all eight miss the same clip plane, one face at a time.
static Mask reference(const s::Instance& o,const w::Projection& p,Mask faces)
{
    if (o.unknownBounds || o.incomplete || o.missingPose || o.impostor) return faces;
    Mask answer=0;
    for (unsigned i=0;i<6;++i) if (faces&(1u<<i))
    {
        unsigned common=63;
        for (int corner=0;corner<8;++corner)
        {
            double x=0,y=0,z=0;
            for (int k=0;k<3;++k)
            {
                double v=((corner>>k)&1 ? o.high[k]+p.margin : o.low[k]-p.margin)-p.apex[k];
                x+=p.right[k]*v; y+=p.up[k]*v; z+=p.forward[k]*v;
            }
            const double a[]={x,-z,z,x,x,-x},b[]={y,y,y,-z,z,y},d[]={z,x,-x,y,-y,-z};
            // Project into the 512-pixel interior. Keep the 16-pixel
            // border on either side, comparing before division by depth.
            const double u=256.*a[i]/(faces==1 ? p.tanX : 1.);
            const double v=256.*b[i]/(faces==1 ? p.tanY : 1.);
            const double extent=272.*d[i];
            common&=unsigned(d[i]<p.nearDepth) | (unsigned(d[i]>p.farDepth)<<1) |
                    (unsigned(u< -extent)<<2) | (unsigned(u>extent)<<3) |
                    (unsigned(v< -extent)<<4) | (unsigned(v>extent)<<5);
        }
        if (!common) answer|=1u<<i;
    }
    return answer;
}
static void frusta()
{
    // At 16 m the narrow projector's nominal half extents are 8 and
    // 4 m. Casters entirely in the guard still feed the edge filter.
    const auto narrow=shadow(.5,.25).projection;
    const w::Guarded guarded(narrow,1);
    for (float sign:{-1.f,1.f})
    {
        const auto test=[&](float x,float y,Mask want) {
            const s::Vec3 point{sign*x,sign*y,-16};
            const auto o=box(1,point,point);
            CHECK(reference(o,narrow,1)==want);
            CHECK(guarded.overlap(o,1)==want);
        };
        test(8.25f,0,1);
        test(0,4.125f,1);
        test(8.5f,4.25f,1);
        test(8.51f,0,0);
        test(0,4.26f,0);
    }
    std::mt19937 rng(54321);
    std::uniform_real_distribution<float> pos(-35,35),width(0,8);
    for (Mask mask:{1,7,25,31,63})
    {
        auto p=shadow(mask&6 ? 1.4 : .4,mask&24 ? 1.7 : .7).projection;
        p.apex={.013,-.012,3576.23}; p.margin=.001;
        p.right={.6,0,.8}; p.forward={.8,0,-.6};
        CHECK(w::layout(mask!=63,p)==mask);
        const w::Guarded g(p,mask);
        s::Instance o;
        for (unsigned trial=0;trial<8000;++trial)
        {
            for (int k=0;k<3;++k)
            {
                o.low[k]=float(p.apex[k])+pos(rng);
                o.high[k]=o.low[k]+width(rng);
            }
            const auto m=reference(o,p,mask);
            CHECK(g.overlap(o,mask)==m);
            CHECK(g.overlap(o,mask&21)==(m&21));
        }
    }
    auto p=shadow(1,1).projection;
    w::Guarded g(p,63);
    // Just inside the front guard and equal to the exact edge.
    CHECK(g.overlap(box(1,{16.5f,0,-16},{17,0,-16}),63)==3);
    CHECK(g.overlap(box(1,{17,0,-16},{17,0,-16}),63)==3);
    CHECK(g.overlap(box(1,{17.01f,0,-16},{18,0,-16}),63)==2);
    auto imp=box(1,{400,0,0},{401,1,1});
    imp.impostor=true;
    CHECK(g.overlap(imp,63)==63);
    reject([&]{g.overlap(imp,127);});
}
static void controls()
{
    auto f=input();
    f.objects={lamp(1,false),lamp(2,true),box(3,{-1,0,-8},{1,1,-7}),
               box(4,{100,100,100},{101,101,101}),box(5,{4,0,0},{5,1,1}),
               box(6,{0,0,100},{1,1,101}),lamp(7,false)};
    f.objects[3].unknownBounds=true;
    f.objects[4].attached=true;
    f.objects[6].attached=true;
    s::Builder builder;
    builder.publish(f);
    ++f.tick;
    const auto frame=builder.publish(f);
    CHECK(frame->view(0).visible.empty() && frame->view(0).allAlpha.empty());
    auto a=shadow(1,1),b=shadow(2,.5),restricted=a,other=a;
    restricted.policy=4; restricted.excluded={2};
    restricted.stamps[1].allocation++;
    other.pose++;
    const std::array views={
        w::View{9,0,{{1,b},{0,a}}},
        w::View{1,1,{{0,a},{1,b},{6,{}}}},
        w::View{4,1,{{0,restricted}}},
        w::View{6,0,{{0,other}}}};
    const auto plan=w::compile(frame,views);
    CHECK(plan.views.size()==4 && plan.fixed.size()==3 && plan.moving.size()==4);
    const auto& main=plan.views[0].ordered;
    const auto& aux=plan.views[1].ordered;
    CHECK(main[0].light==1 && main[1].light==0 && aux[0].light==0 && aux[1].light==1);
    CHECK(main[1].fixed==aux[0].fixed && main[1].moving==aux[0].moving);
    CHECK(plan.views[3].ordered[0].fixed==aux[0].fixed && plan.views[3].ordered[0].moving!=aux[0].moving);
    CHECK(aux[2].fixed==s::none && aux[2].moving==s::none);
    CHECK(plan.demands.at(3).size()==2 && plan.demands.at(4).size()==1);
    const auto idx=aux[0].fixed;
    auto select=[&](Index i,Mask mask) {
        const auto& p=plan.fixed.at(i);
        return plan.fixedCasters(p.policy,{p.demand,mask});
    };
    const auto fixed=select(idx,63);
    CHECK(fixed.size()==3 && fixed[0].faces==1 && fixed[2].draw==2);
    CHECK(frame->draws[fixed[1].draw].coverage==s::Coverage::blend);
    CHECK(select(plan.views[2].ordered[0].fixed,63).empty());
    const auto moving=plan.movingWorldCasters(aux[0].moving);
    CHECK(moving.size()==3 && moving[0].faces==63 && plan.compositeParts==s::List{4});
    CHECK(select(idx,0).empty());
    CHECK(select(idx,2).empty());
    CHECK(select(main[0].fixed,7).size()==3);
    reject([&]{select(main[0].fixed,63);});
    reject([&]{plan.fixedCasters(4,{plan.fixed[idx].demand,63});});
    auto invalid=[&](auto change) {
        auto bad=views;
        change(bad);
        reject([&]{w::compile(frame,bad);});
    };
    invalid([](auto& v){v[1].id=9;});
    invalid([](auto& v){v[0].ordered[0].light=6;});
    invalid([](auto& v){v[1].ordered.push_back(v[1].ordered[0]);});
    invalid([](auto& v){v[1].ordered[0].shadow->projection.apex[2]+=.01;});
    invalid([](auto& v){v[1].ordered[0].shadow->stamps[4].allocation++;});
    invalid([](auto& v){v[0].ordered[0].shadow->stamps[1].projection++;});
    invalid([](auto& v){v[0].ordered[0].shadow->projection.up={};});
    invalid([](auto& v){v[0].ordered[0].shadow->projection.farDepth=0;});
    invalid([](auto& v){v[2].ordered[0].shadow->policy=3;});
    l::Cache cache;
    auto demands=plan.demands.at(3);
    for (unsigned tick=1;tick<=5;++tick)
    {
        if (tick==3) demands[1].stamps[2].allocation++;
        if (tick==5) for (auto& stamp:demands[1].stamps) ++stamp.projection;
        auto submission=cache.begin(tick,1,3,demands);
        const auto groups=submission.lights();
        CHECK(groups.size()==2 && groups[0].request.key.lamp==1);
        if (tick<3)
        {
            CHECK(plan.producer(3,groups[0])==idx);
            CHECK(plan.fixedCasters(3,groups[0]).size()==(tick==1 ? 3 : 0));
        }
        else reject([&]{plan.fixedCasters(3,groups[0]);});
        CHECK(groups[0].redraw==(tick==2 ? 0u : tick==3 ? 4u : 63u));
        CHECK(groups[1].redraw==(tick==1 ? 7u : 0u));
        const std::array done={tick==3 ? 0u : groups[0].redraw,groups[1].redraw};
        CHECK(cache.finish(submission,done).size()==(tick==3 ? 1 : 2));
    }
}

// Replay anonymous M1LT face records in first-submission order. This
// stream supplies the observed lights, aspect and FOV, not transforms,
// shadow revisions or a second view. Use a synthetic second consumer
// and check complete face masks, including originally missing sides.
static void observed(const char* file)
{
    static_assert(std::endian::native==std::endian::little);
    std::ifstream in(file,std::ios::binary);
    auto word=[&] {
        std::uint32_t x;
        CHECK(in.read(reinterpret_cast<char*>(&x),4).good());
        return x;
    };
    CHECK(word()==0x544c314d && word()==1);
    std::size_t lights=0,faces=0,original=0;
    Index displays=0;
    while (in.peek()!=std::char_traits<char>::eof())
    {
        const auto display=word();
        CHECK(display==++displays && display<=32768);
        for (int i=0;i<6;++i) word(); // three timestamps
        auto spots=word(),bulbs=word();
        const auto n=std::uint64_t(spots)+bulbs;
        CHECK(n<=(1u<<20));
        auto scene=input();
        scene.tick=display;
        std::map<std::pair<Index,bool>,Index> ids;
        w::View primary{1,0,{}};
        std::vector<Mask> actual;
        for (std::size_t i=0;i<n;++i)
        {
            const auto key=word(),code=word(),width=word();
            const auto fov=std::bit_cast<float>(word()),aspect=std::bit_cast<float>(word());
            const bool point=(code&8)!=0;
            const auto face=code&7;
            CHECK(key && code<14 && face<(point ? 6u : 5u) && width && aspect>0 &&
                  s::finite(aspect) && (point ? fov==0 : fov>0 && fov<3.1));
            auto& count=point ? bulbs : spots;
            CHECK(count>0);
            --count;
            const auto [it,first]=ids.try_emplace({key,point},s::index(ids.size()));
            const auto id=it->second;
            const double y=point ? 1. : std::tan(.5*fov);
            if (first)
            {
                auto o=lamp(id+1,!point);
                o.lamp->cone[0]=fov;
                scene.objects.push_back(o);
                primary.ordered.push_back({id,shadow(y*aspect,y)});
                actual.push_back(0);
            }
            const auto& p=primary.ordered[id].shadow->projection;
            CHECK(p.tanX==y*aspect && p.tanY==y);
            actual[id]|=1u<<face;
        }
        CHECK(!spots && !bulbs);
        auto secondary=primary;
        secondary.id=2; secondary.sceneView=1;
        std::reverse(secondary.ordered.begin(),secondary.ordered.end());
        const std::array views={std::move(primary),std::move(secondary)};
        const auto plan=w::compile(s::Builder{}.publish(std::move(scene)),views);
        CHECK(plan.fixed.size()==ids.size() && plan.moving.size()==ids.size());
        lights+=ids.size();
        for (std::size_t i=0;i<ids.size();++i)
        {
            const auto& a=plan.views[0].ordered[i];
            const auto& b=plan.views[1].ordered[ids.size()-1-i];
            CHECK(a.light==i && b.light==i && a.fixed==b.fixed && a.moving==b.moving);
            const auto required=plan.fixed[a.fixed].demand.faces;
            CHECK(!(actual[i]&~required));
            original+=std::popcount(actual[i]);
            faces+=std::popcount(required);
        }
    }
    CHECK(displays && lights && original && faces>=original);
    std::cout<<"M1LT displays "<<displays<<", lamp submissions "<<lights<<", observed faces "
             <<original<<", complete faces "<<faces<<", shared second view "<<lights<<'\n';
}

int main(int argc,char** argv)
try
{
    frusta();
    controls();
    std::cout<<"40,000 guarded boxes, narrow projector edges, independent views, caster and lamp order, cache retry passed\n";
    for (int i=1;i<argc;++i) observed(argv[i]);
    return 0;
}
catch (const std::exception& e)
{
    std::cerr<<e.what()<<'\n';
    return 1;
}
