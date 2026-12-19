// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/lamp_layers.h"
#include <iostream>
#include <random>
#include <set>

using namespace render::lamps;
using Pair=std::pair<unsigned,unsigned>;
using Location=std::map<Pair,unsigned>;
using Rows=std::vector<std::array<unsigned,6>>;
#define CHECK(x) do { if (!(x)) throw std::runtime_error("lamp layers mismatch at " + std::to_string(__LINE__)); } while (0)

template<class Exception,class Fn> void reject(Fn fn)
{
    try { fn(); }
    catch (const Exception&) { return; }
    throw std::runtime_error("invalid lamp layer operation accepted");
}

static Job job(unsigned slot,Mask mask,Id lamp)
{
    Demand d{{lamp,1},mask,0};
    d.stamps.fill({1,1,1,0});
    return {{d,mask},slot};
}

static void controls()
{
    reject<std::invalid_argument>([]{Layers(0);});
    Layers bank(6);
    const auto x=job(9,7,1),y=job(4,1,2),z=job(9,25,3);
    // Three owners of slot 9 require five layers together. Slot 4 needs
    // one more. No job may see an inactive face from a different owner.
    const std::array jobs={x,y,z,job(9,7,4)};
    const auto rows=bank.assign(jobs);
    CHECK(rows[0]==rows[3] && rows[0][0]==rows[2][0]);
    CHECK(rows[0][3]==UINT32_MAX && rows[2][1]==UINT32_MAX);
    CHECK(rows[1][0]!=rows[0][0]);
    CHECK(bank.assign(jobs)==rows);
    const std::array reverse={jobs[3],z,y,x};
    CHECK(bank.assign(reverse)==Rows(rows.rbegin(),rows.rend()));
    CHECK(Layers(6).assign(reverse)==Rows(rows.rbegin(),rows.rend()));

    // Drop three pairs and reuse their holes without relocating high
    // surviving layers. A rejected request must preserve the old bank.
    CHECK(bank.assign(std::array{z})[0]==rows[2]);
    const std::array changed={job(1,7,5),z};
    const auto second=bank.assign(changed);
    CHECK(second[1]==rows[2] && second[1][4]==5);
    reject<std::length_error>([&]{bank.assign(std::array{job(0,63,6),y});});
    reject<std::invalid_argument>([&]{bank.assign(std::array{job(3,0,9)});});
    reject<std::invalid_argument>([&]{bank.assign(std::array{job(3,64,9)});});
    CHECK(bank.assign(changed)==second);
    bank.reset();
    const auto cold=bank.assign(std::array{z});
    CHECK(cold[0]!=rows[2] && cold==Layers(6).assign(std::array{z}));
    bank.assign(jobs);
    CHECK(bank.assign({}).empty());
    CHECK(bank.assign(std::array{z})==cold);
    CHECK(Layers(1).assign(std::array{job(UINT32_MAX-1,1,1)})[0][0]==0);
}

static void randomized()
{
    std::mt19937 rng(4711);
    constexpr Mask layouts[]={1,7,25,31,63};
    unsigned overflow=0,accepted=0,survivors=0,repeated=0;
    for (unsigned limit:{1,5,12,24,35,66})
    {
        Layers bank(limit);
        Location prior;
        std::vector<Job> previous;
        Rows old;
        for (unsigned trial=0;trial<2048;++trial)
        {
            std::vector<Job> jobs;
            std::set<Pair> demand;
            for (unsigned n=rng()%19;n;--n)
            {
                const auto slot=unsigned(rng()%11);
                const auto mask=layouts[rng()%5];
                jobs.push_back(job(slot,mask,n));
                for (unsigned i=0;i<6;++i) if (mask&(1u<<i)) demand.emplace(slot,i);
            }
            if (demand.size()>limit)
            {
                reject<std::length_error>([&]{bank.assign(jobs);});
                CHECK(bank.assign(previous)==old);
                ++overflow;
                continue;
            }
            const auto rows=bank.assign(jobs);
            CHECK(rows.size()==jobs.size());
            Location next;
            std::set<unsigned> used;
            for (std::size_t j=0;j<jobs.size();++j)
            for (unsigned i=0;i<6;++i)
            {
                const auto layer=rows[j][i];
                if (!(jobs[j].group.request.faces&(1u<<i)))
                {
                    CHECK(layer==UINT32_MAX);
                    continue;
                }
                CHECK(layer<limit);
                const Pair key{jobs[j].slot,i};
                if (prior.contains(key)) { ++survivors; CHECK(prior.at(key)==layer); }
                const auto [it,first]=next.emplace(key,layer);
                if (first) CHECK(used.insert(layer).second);
                else { ++repeated; CHECK(it->second==layer); }
            }
            CHECK(next.size()==demand.size());
            CHECK(bank.assign(jobs)==rows);
            prior=std::move(next);
            previous=std::move(jobs);
            old=rows;
            ++accepted;
        }
    }
    CHECK(accepted>4000 && overflow>4000 && survivors>10000 && repeated>10000);
}

// Independently simulate depth writes and reads in pool order. All
// authored faces must contain this lamp even on a partial or clean hit.
static void streaming()
{
    Pool pool(5,2);
    Layers bank(5*6);
    std::array<std::pair<Id,Id>,5*6> depth{};
    std::vector<Demand> scene;
    constexpr Mask layout[]={63,25,7,1,31,63,7,1,25};
    for (unsigned i=0;i<9;++i) scene.push_back(job(0,layout[i],i+1).group.request);
    unsigned clean=0,partial=0;
    for (Id serial=1;serial<=512;++serial)
    {
        ++scene[0].stamps[0].opaque;
        std::rotate(scene.begin(),scene.begin()+1,scene.end());
        const auto jobs=pool.begin(serial,1,1,scene);
        const auto rows=bank.assign(jobs);
        std::vector<Mask> done;
        for (std::size_t j=0;j<jobs.size();++j)
        {
            const auto& d=scene[j];
            const auto redraw=jobs[j].group.redraw;
            clean+=!redraw;
            partial+=redraw && redraw!=d.faces;
            for (unsigned i=0;i<6;++i) if (d.faces&(1u<<i))
            {
                auto& texel=depth.at(rows[j][i]);
                const std::pair expected{d.key.lamp,d.stamps[i].opaque};
                if (redraw&(1u<<i)) texel=expected;
                CHECK(texel==expected);
            }
            done.push_back(redraw);
        }
        CHECK(pool.finish(done));
    }
    CHECK(clean && partial);
}

int main()
try
{
    controls();
    randomized();
    streaming();
    std::cout<<"PASS 12288 layer assignments, atomic overflow and 512 streamed displays\n";
    return 0;
}
catch (const std::exception& e)
{
    std::cerr<<e.what()<<'\n';
    return 1;
}
