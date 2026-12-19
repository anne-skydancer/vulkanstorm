// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/newview/llshadowadmission.h"
#include <array>
#include <chrono>
#include <iostream>
#include <limits>
#include <random>
#include <cstdlib>

using namespace llshadowadmission;
void verify(bool ok,int line)
{
    if (!ok) { std::cerr<<"Shadow admission invariant failed on line "<<line<<'\n'; std::exit(1); }
}
#define check(condition) verify((condition),__LINE__)

Group make(Word lamp, Word current, Word prior, float score)
{
    Group g;
    g.lamp=lamp; g.requested=current; g.previous=prior; g.score=score;
    g.casters=count(current); g.prediction=.1f*float(g.casters);
    return g;
}

void cases()
{
    check(std::abs(energy(1,3,1.5f,.5f)-2.f/9.f)<1e-6f);
    check(!energy(1,0,1,1) && !energy(1,2,2,1) && !energy(1,1,-1,1));
    check(!energy(std::numeric_limits<float>::infinity(),1,.5f,1));
    std::vector<Group> jobs={make(3,63,0,1.1f),make(2,63,5,1.f),make(4,1,2,.5f),make(1,0,63,.7f)};
    auto noop=[](const Group&,Word) {};
    auto ok=[](const Group&){return true;};
    auto zero=[](){return 0.f;};
    auto s=execute(jobs,{7,1.f,96},zero,ok,noop);
    check(s.selected==7 && s.groups==2 && s.restored==7 && s.byCount==6);
    check(jobs[0].lamp==2 && jobs[0].submitted==63 && jobs[3].submitted==1);
    // Lamp 2 has priority but a coherent six-face group cannot be split.
    s=execute(jobs,{5,1.f,96},zero,ok,noop);
    check(s.selected==1 && s.byCount==12);
    s=execute(jobs,{24,0.f,96},zero,ok,noop);
    check(!s.selected && s.restored==9 && s.byTime==13);
    s=execute(jobs,{24,1.f,2},zero,ok,noop);
    check(s.selected==1 && s.draws==1);
    float clock=0;
    s=execute(jobs,{},[&]{return clock;},[&](const Group&){clock+=5; return true;},noop);
    check(s.selected==6 && s.byTime==7);
    jobs[0].valid=false;
    s=execute(jobs,{},zero,ok,noop);
    check(s.invalid==6 && s.selected==7);
    jobs={make(1,3,4,1)};
    Word retired=0;
    s=execute(jobs,{},zero,[](const Group&){return false;},[&](const Group&,Word mask){retired=mask;});
    check(s.rollbacks==1 && !s.selected && s.restored==3 && retired==7);
    jobs={make(1,63,0,1.1f),make(2,63,0,1.f),make(3,63,0,100.f)};
    jobs[0].receiver=jobs[1].receiver=true;
    jobs[1].resident=true;
    jobs[1].casters=144;
    s=execute(jobs,{},zero,ok,noop);
    check(s.selected==6 && s.draws==144 && jobs[0].lamp==2 && jobs[0].submitted==63);

    // Recorded failure, display 588. Recreate 324 requests under the
    // observed pressure, with a synthetic grouping and a crowded face.
    jobs.clear();
    for (Word i=0;i<54;++i)
    {
        auto g=make(i,63,63,0);
        g.casters=6*64;
        g.prediction=std::numeric_limits<float>::infinity();
        jobs.push_back(g);
    }
    // Use the viewer's actual no-recorder policy, never inject a "full"
    // flag into this regression. The sub-4.6 path is a negative control.
    constexpr auto direct=policy(4.6f);
    static_assert(direct.currentPose && direct.casterCount(64,24)==64);
    static_assert(!policy(4.5f).currentPose && policy(4.5f).casterCount(64,24)==24);
    constexpr auto full=direct.budget();
    s=execute(jobs,policy(4.5f).budget(),[]{return 200.f;},ok,noop);
    check(s.fallback==324 && !s.selected);
    s=execute(jobs,full,[]{return 200.f;},ok,noop);
    check(s.selected==324 && !s.fallback && s.groups==54 && s.draws==324*64 && !s.restored);
    std::cout<<"GL 4.6 current pose: "<<s.selected<<" faces, "<<s.draws<<" caster visits, "
             <<s.fallback<<" fallback\n";
    jobs[0].valid=false;
    s=execute(jobs,full,zero,[](const Group& g){return g.lamp!=1;},noop);
    check(s.invalid==6 && s.restored==12 && s.rollbacks==1 && s.selected==312 && s.fallback==12);
}

int main()
{
    cases();
    // Model independent six-face depth regions. Zero denotes the immutable
    // fixed scene. Every dynamic value carries the actual producing display.
    constexpr Word lamps=256, rounds=2048;
    std::mt19937 rng(3921);
    std::array<std::array<Word,6>,lamps> depth{};
    std::array<Word,lamps> active{};
    std::vector<double> timings;
    Word submitted=0, retired=0, failed=0;
    std::vector<Group> jobs;
    for (Word display=1;display<=rounds;++display)
    {
        jobs.clear();
        for (Word i=0;i<lamps;++i)
        {
            auto g=make(i,rng()%64,active[i],float(rng()%16)*.1f);
            g.valid=(rng()%40)!=0;
            g.casters*=1+rng()%8;
            jobs.push_back(g);
        }
        std::shuffle(jobs.begin(),jobs.end(),rng);
        float elapsed=0;
        auto before=std::chrono::steady_clock::now();
        auto stats=execute(jobs,{},[&]{return elapsed;},[&](const Group& g) {
            for (Word f=0;f<6;++f) if (g.requested&(1u<<f))
            {
                depth[g.lamp][f]=display;
                elapsed+=.1f;
                if (rng()%200==0) return false;
            }
            return true;
        },[&](const Group& g, Word mask) {
            for (Word f=0;f<6;++f) if (mask&(1u<<f)) depth[g.lamp][f]=0;
        });
        timings.push_back(std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-before).count());
        check(stats.selected<=24 && stats.draws<=144 && stats.selected+stats.fallback==stats.faces);
        for (const auto& g:jobs)
        {
            check(!g.submitted || (g.valid && g.submitted==g.requested));
            active[g.lamp]=g.submitted;
            for (Word f=0;f<6;++f)
                check(depth[g.lamp][f]==((g.submitted&(1u<<f)) ? display : 0));
        }
        submitted+=stats.selected; retired+=stats.restored; failed+=stats.rollbacks;
    }
    check(submitted && retired && failed);
    std::sort(timings.begin(),timings.end());
    std::cout<<"PASS "<<rounds<<" displays, "<<lamps<<" lamps, "<<rounds*lamps*6
             <<" face checks, "<<submitted<<" admitted, "<<retired<<" restored, "<<failed
             <<" rollbacks, zero stale or mixed groups. Mock submission median/p95 us "
             <<timings[rounds/2]<<" / "<<timings[rounds*95/100]<<"\n";
}
