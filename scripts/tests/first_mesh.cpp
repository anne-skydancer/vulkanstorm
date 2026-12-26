// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../indra/newview/llfirstmesh.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
using llfirstmesh::Budget;
using llfirstmesh::Gate;
using llfirstmesh::Scan;
constexpr double limit=60.;

void check(bool valid,const char* why)
{
    if (!valid) throw std::runtime_error(why);
}

// the checks of a wearer in view, once a second, up to but not including the last moment
void watch(Gate& gate,const Scan& scan,int from,int to)
{
    for (int second=from+1;second<to;++second)
        check(gate.pending(scan,second,limit) && !gate.expired,"released while watched");
}

void budgets()
{
    // Bits 0..3 name the possible new requests at each current level
    // (-1, 0, 1, 2, 3). Both upward and downward changes use the budget.
    constexpr unsigned changes[]={15,14,13,11,7};
    for (unsigned used=0;used<=32;++used)
    for (unsigned local=0;local<=8;++local)
    for (int current=-1;current<=3;++current)
    for (int target=-1;target<=4;++target)
    {
        Budget budget{45,used};
        Scan scan;
        scan.requests=local;
        const bool changed=target>=0 && target<=3 && (changes[current+1]&(1u<<target));
        const bool grant=changed && used<32 && local<8;
        check(scan.promote(current,target,budget,45)==grant,"promotion admission");
        check(scan.requests==local+grant && budget.issued==used+grant,"promotion accounting");
    }

    Budget budget;
    for (unsigned frame:{0u,1u,std::numeric_limits<unsigned>::max(),0u})
    {
        Scan outfits[5];
        for (auto& scan:outfits)
        {
            check(!scan.promote(2,2,budget,frame) && !scan.promote(1,-1,budget,frame),
                  "unchanged or unknown level charged");
            for (int i=0;i<12;++i) scan.promote(0,2,budget,frame);
        }
        check(budget.frame==frame && budget.issued==32,"frame budget or wrap");
        for (unsigned i=0;i<5;++i)
            check(outfits[i].requests==(i<4 ? 8u : 0u),"per-wearer limit or cross-wearer spill");
    }
}

void readiness()
{
    // For each resolved target, bits identify all acceptable resident
    // levels. A missing asset or an unresolved skin invalidates every bit.
    constexpr unsigned ready[]={15,14,12,8};
    for (int target=-1;target<=4;++target)
    for (int resident=-1;resident<=3;++resident)
    for (const bool geometry:{false,true})
    for (const bool skin:{false,true})
    {
        Gate gate;
        Scan scan;
        scan.check(target,resident,geometry,skin);
        const bool known=target>=0 && target<=3;
        const bool sufficient=known && resident>=0 && (ready[target]&(1u<<resident));
        const bool wait=!(geometry && skin && sufficient);
        check(scan.meshes==1 && scan.waiting==unsigned(wait),"mesh readiness");
        for (int level=0;level<4;++level)
            check(scan.levels[level]==unsigned(level==target),"resolved target count");
        check(gate.pending(scan,10.,limit)==wait && !gate.expired,"initial decision");
        if (!wait)
        {
            check(gate.start<0. && !scan.lower,"ready scan started a deadline");
            continue;
        }
        watch(gate,scan,10,70);
        check(gate.pending(scan,std::nextafter(70.,0.),limit) && !gate.expired,
              "incomplete or lower mesh admitted before deadline");
        check(!gate.pending(scan,70.,limit) && gate.expired && gate.start==10.,
              "deadline boundary");
    }
}

void outfit()
{
    Budget budget;
    Gate gate;
    Scan initial;
    initial.check(3,3,true,false);  // body waiting for skin
    initial.check(2,0,true,true);   // coat has temporary geometry
    initial.check(1,1,false,true);  // shoes waiting for geometry
    initial.check(-1,-1,false,false); // linked piece has no drawable yet
    check(initial.promote(0,2,budget,4) && initial.promote(0,1,budget,4),"outfit requests");
    check(gate.pending(initial,0.,limit) && gate.last.waiting==4 && gate.last.lower==1 &&
          gate.promotions==2 && gate.lowerScans==1,"whole outfit not held");

    Scan partial;
    partial.check(3,3,true,true);
    partial.check(2,2,true,true);
    partial.check(1,1,true,true);
    partial.check(2,2,true,false);
    check(gate.pending(partial,5.,limit) && gate.last.waiting==1 && !gate.last.lower,
          "last linked skin did not hold outfit");

    // The camera approaches before the last skin arrives. Both worn
    // pieces now need a finer level even though the previous demand was met.
    Scan nearView;
    nearView.check(3,3,true,true);
    nearView.check(3,2,true,true);
    nearView.check(2,1,true,true);
    nearView.check(2,2,true,true);
    check(nearView.promote(2,3,budget,5) && nearView.promote(1,2,budget,5),"camera requests");
    check(gate.pending(nearView,8.,limit) && gate.last.waiting==2 && gate.last.lower==2 &&
          gate.start==0. && gate.lowerScans==2 && gate.promotions==4,"approach or timer reset");

    Scan farView;
    farView.check(2,3,true,true);
    farView.check(1,2,true,true);
    farView.check(1,1,true,true);
    farView.check(0,2,true,true);
    check(!gate.pending(farView,9.,limit) && !gate.expired && gate.last.meshes==4,
          "finer resident blocked receding camera");
}

void gapsAndFailures()
{
    // The repository resolves absent authored levels upstream. Exercise
    // its possible outputs without implementing a second LOD resolver.
    Gate gaps;
    Scan missing;
    missing.check(1,0,true,true); // requested 3, highest authored is 1
    missing.check(2,2,true,true); // requested 1, first authored is 2
    check(gaps.pending(missing,30.,limit) && gaps.last.waiting==1,"authored gap");
    Scan available;
    available.check(1,1,true,true);
    available.check(2,2,true,true);
    check(!gaps.pending(available,31.,limit) && !gaps.expired,"authored alternatives");

    Gate detached;
    check(detached.pending(missing,3.,limit),"missing linked object");
    Scan remaining;
    remaining.check(2,2,true,true);
    check(!detached.pending(remaining,4.,limit) && detached.last.meshes==1 &&
          !detached.last.waiting,"detached object left stale demand");

    Gate failure;
    Scan failed;
    ++failed.failed; // viewer reports a terminal failure outside check()
    check(!failure.pending(failed,1.,limit) && failure.last.failed==1 && !failure.expired,
          "terminal failure stranded wearer");
    Gate stalled;
    for (int second=0;second<60;++second)
    {
        Scan current;
        ++current.failed;
        current.check(3,second%3,true,true);
        current.check(1,1,true,second>5);
        check(stalled.pending(current,100.+second,limit) && !stalled.expired,
              "failure or progress released lower geometry early");
    }
    check(!stalled.pending(missing,160.,limit) && stalled.expired &&
          stalled.lowerScans==61 && stalled.start==100.,"notifications extended deadline");
}

// A request on the retry schedule holds the cloud past the deadline. What
// waits for anything else does not, and the clock is not started again.
void retries()
{
    Gate gate;
    Scan asked;
    asked.check(3,0,true,true);
    asked.check(-1,-1,false,false);
    asked.asked=1;
    check(gate.pending(asked,0.,limit),"asked mesh released at once");
    watch(gate,asked,0,1001);
    Scan given;
    ++given.failed; // the request was given up
    given.check(-1,-1,false,false);
    check(!gate.pending(given,1001.,limit) && gate.expired && gate.start==0.,
          "a piece nothing was asked for held the wearer");
}

// Out of view a wearer is not checked. That time is not waiting: back in view
// the wanted detail must be asked for and shown, not the lowest one.
void outOfView()
{
    Gate gate;
    Scan low;
    low.check(3,0,true,true);
    check(gate.pending(low,0.,limit),"lower mesh admitted at once");
    watch(gate,low,0,20);
    check(gate.pending(low,400.,limit) && !gate.expired,"the time out of view released lower geometry");
    // 19 s watched, 5 s of the pause: 36 s are left
    check(gate.start==376.,"the pause was not left out");
    watch(gate,low,400,436);
    check(!gate.pending(low,436.,limit) && gate.expired,"the limit no longer ends the wait");
    // in and out of view: each long pause counts 5 s, so the twelfth ends the wait
    Gate glances;
    check(glances.pending(low,0.,limit),"lower mesh admitted at once");
    for (int glance=1;glance<12;++glance)
        check(glances.pending(low,100.*glance,limit) && !glances.expired,"a glance released lower geometry");
    check(!glances.pending(low,1200.,limit) && glances.expired,"glances never end the wait");
}
}

int main()
{
    try
    {
        budgets();
        readiness();
        outfit();
        gapsAndFailures();
        retries();
        outOfView();
        std::cout<<"PASS first mesh budgets, skin, geometry, distance, authored gaps, detach, failures and deadline\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
