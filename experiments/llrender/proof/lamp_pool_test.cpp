// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/lamp_pool.h"
#include <bit>
#include <fstream>
#include <iostream>
#include <random>

using namespace render::lamps;

#define CHECK(x) do { if (!(x)) throw std::runtime_error("lamp pool mismatch at " + std::to_string(__LINE__)); } while (0)
template<class F> void reject(F fn)
{
    try { fn(); }
    catch (const std::logic_error&) { return; }
    throw std::runtime_error("invalid pool operation accepted");
}

static Demand demand(Id id,Mask faces=63,Id projection=1)
{
    Demand d{{id,1},faces,0};
    d.stamps.fill({projection,1,1,0});
    return d;
}

static std::vector<Mask> draws(const std::vector<Job>& jobs)
{
    std::vector<Mask> result;
    for (const auto& j:jobs) result.push_back(j.group.redraw);
    return result;
}

static void controls()
{
    reject([]{Pool(0);});
    reject([]{Pool(2,0);});
    Pool p(3);
    const auto a=demand(1), b=demand(2,7), c=demand(3,25), d=demand(4,1);
    auto set=std::array{a,b,c};
    auto bad=[&](auto change) {
        auto copy=set;
        change(copy[1]);
        reject([&]{p.begin(1,1,1,copy);});
    };
    bad([&](auto& x){x=a;});
    bad([&](auto& x){x=a; x.key.generation++;});
    bad([](auto& x){x.key.lamp=0;});
    bad([](auto& x){x.key.generation=0;});
    bad([](auto& x){x.faces=3;});
    bad([](auto& x){x.moving=8;});
    bad([](auto& x){x.stamps[1].projection++;});
    bad([](auto& x){x.stamps[2].opaque=0;});
    bad([](auto& x){x.stamps[0].allocation=0;});
    reject([&]{p.begin(0,1,1,set);});
    reject([&]{p.begin(1,0,1,set);});
    reject([&]{p.begin(1,1,0,set);});
    reject([&]{p.finish({});});
    const auto cold=p.begin(1,1,1,set);
    CHECK(draws(cold)==std::vector<Mask>({63,7,25}));
    reject([&]{p.begin(2,1,1,set);});
    reject([&]{p.finish({});});
    reject([&]{p.finish(std::array{63u,8u,25u});});
    CHECK(p.finish(draws(cold)));
    reject([&]{p.begin(1,1,1,set);});
    reject([&]{p.finish(draws(cold));});

    set={c,a,b};
    set[2].moving=3;
    set[2].stamps[4].opaque++; // unused face
    set[1].stamps[0].opaque++;
    set[1].stamps[4].allocation++;
    set[1].stamps[5].tint++;
    auto changed=p.begin(2,1,1,set);
    CHECK(changed[0].slot==2 && changed[1].slot==0 && changed[2].slot==1);
    CHECK(draws(changed)==std::vector<Mask>({0,49,0}));
    CHECK(!p.finish(std::array{0u,17u,0u}));
    auto retry=p.begin(3,1,1,set);
    CHECK(draws(retry)==std::vector<Mask>({0,63,0}));
    CHECK(p.finish(draws(retry)));
    set[0].key.generation++;
    set[2].faces=31;
    auto revised=p.begin(4,1,1,set);
    CHECK(draws(revised)==std::vector<Mask>({25,0,31}));
    CHECK(p.finish(draws(revised)));
    for (Id i:{5,6})
    {
        auto reset=p.begin(i,2,i-4,set);
        CHECK(draws(reset)==std::vector<Mask>({25,63,31}));
        CHECK(p.finish(draws(reset)));
    }
    CHECK(p.begin(7,2,2,{}).empty() && p.finish({}));
    // A newcomer before two hits must never displace either one.
    auto pinned=p.begin(8,2,2,std::array{d,set[2],set[0]});
    CHECK(draws(pinned)==std::vector<Mask>({1,0,0}));
    CHECK(p.finish(draws(pinned)));
}

static void pressure()
{
    auto a=demand(1),b=demand(2),c=demand(3),d=demand(4),e=demand(5);
    Pool p(3);
    CHECK(p.finish(draws(p.begin(1,1,1,std::array{a,b,c}))));
    for (Id i=2;i<100;++i)
    {
        // The last occupant from the previous display must redraw if
        // an earlier overflow job has already overwritten its slot.
        auto jobs=p.begin(i,1,1,std::array{d,a,e,b,c});
        CHECK(jobs[1].slot==a.key.lamp-1 && jobs[3].slot==b.key.lamp-1);
        CHECK(jobs[0].slot==2 && jobs[2].slot==2 && jobs[4].slot==2);
        CHECK(draws(jobs)==std::vector<Mask>({63,0,63,0,63}));
        CHECK(p.finish(draws(jobs)));
        std::swap(a,b);
        std::swap(d,e);
    }
    auto failed=p.begin(100,1,1,std::array{a,d,b,e});
    CHECK(failed[3].group.redraw==63);
    CHECK(!p.finish(std::array{0u,63u,0u,1u}));
    auto resume=p.begin(101,1,1,std::array{e,a,b});
    CHECK(draws(resume)==std::vector<Mask>({63,0,0}));
    CHECK(p.finish(draws(resume)));
    // A failed intermediate write fails the display. A later complete
    // overwrite can survive. No reader of the failed lamp can hit it.
    Pool one(1,8);
    auto pair=one.begin(1,1,1,std::array{a,b});
    CHECK(pair[0].slot==0 && pair[1].slot==0);
    CHECK(!one.finish(std::array{0u,63u}));
    auto again=one.begin(2,1,1,std::array{b,a});
    CHECK(draws(again)==std::vector<Mask>({0,63}));
    CHECK(one.finish(draws(again)));
    Pool wide(10,8);
    std::vector<Demand> many;
    for (unsigned i=1;i<=27;++i) many.push_back(demand(i));
    auto packed=wide.begin(1,1,1,many);
    for (unsigned i=0;i<packed.size();++i)
        CHECK(packed[i].slot==(i<2 ? i : 2+(i-2)%8));
    CHECK(wide.finish(draws(packed)));
    many.resize(10);
    CHECK(wide.finish(draws(wide.begin(2,1,1,many))));
    std::reverse(many.begin(),many.end());
    auto fit=wide.begin(3,1,1,many);
    CHECK(draws(fit)==std::vector<Mask>(10,0));
    CHECK(wide.finish(draws(fit)));
}

static void cancellation()
{
    Pool p(2);
    const auto a=demand(1), b=demand(2,7);
    const auto set=std::array{a,b};
    reject([&]{p.abort();});
    CHECK(p.finish(draws(p.begin(1,1,1,set))));
    auto overflow=p.begin(5,1,1,std::array{a,b,demand(3)});
    CHECK(overflow[0].group.redraw==0);
    p.abort();
    reject([&]{p.finish(draws(overflow));});
    reject([&]{p.abort();});
    reject([&]{p.begin(4,1,1,set);});
    const auto retry=p.begin(5,1,1,set);
    CHECK(draws(retry)==std::vector<Mask>({63,7}));
    CHECK(p.finish(draws(retry)));
    reject([&]{p.begin(5,1,1,set);});
    auto clean=p.begin(6,1,1,set);
    CHECK(draws(clean)==std::vector<Mask>({0,0}));
    p.abort();
    CHECK(p.finish(draws(p.begin(7,1,1,set))));
}

// Compare all face decisions to the existing unbounded Cache when all
// lamps fit, including failures and repairs in different caller orders.
static void equivalent()
{
    std::mt19937 rng(919);
    std::array set={demand(1,1),demand(2,7),demand(3,25),demand(4,31),demand(5)};
    Cache cache;
    Pool pool(5,8);
    for (Id i=1;i<=4096;++i)
    {
        std::shuffle(set.begin(),set.end(),rng);
        auto& d=set[0];
        auto& stamp=d.stamps[rng()%6];
        switch (rng()%5)
        {
            case 0: for (auto& f:d.stamps) ++f.projection; break;
            case 1: ++stamp.opaque; break;
            case 2: ++stamp.allocation; break;
            case 3: ++stamp.tint; break;
            default: d.moving^=d.faces; break;
        }
        auto ref=cache.begin(i,1+i/73,1+i/227,set);
        auto jobs=pool.begin(i,1+i/73,1+i/227,set);
        auto done=draws(jobs);
        std::array<Mask,5> sorted{};
        for (std::size_t j=0;j<jobs.size();++j)
        {
            const auto idx=std::size_t(set[j].key.lamp-1);
            CHECK(jobs[j].group.request.key==set[j].key && done[j]==ref.lights()[idx].redraw);
            if (rng()%13==0) done[j]=0;
            sorted[idx]=done[j];
        }
        CHECK(pool.finish(done)==(cache.finish(ref,sorted).size()==set.size()));
    }
}

// lamp_pool.py sends anonymous, validated M1LT demands. Independently
// simulate the physical slot contents after each job in consumer order.
static void replay(const char* file,unsigned capacity,unsigned width)
{
    static_assert(std::endian::native==std::endian::little);
    std::ifstream in(file,std::ios::binary);
    auto word=[&] {
        std::uint32_t x;
        CHECK(in.read(reinterpret_cast<char*>(&x),4).good());
        return x;
    };
    Pool pool(capacity,width);
    std::vector<Demand> actual(capacity);
    std::vector<Id> used(capacity);
    Id serial=0,groups=0,faces=0,pressure=0,aliases=0,changes=0;
    while (in.peek()!=std::char_traits<char>::eof())
    {
        const auto n=word();
        CHECK(n<=(1u<<20));
        std::vector<Demand> set;
        set.reserve(n);
        for (unsigned i=0;i<n;++i)
        {
            const auto key=word(),generation=word(),mask=word(),fov=word(),aspect=word();
            auto d=demand(key,mask,Id(aspect)<<32|fov);
            d.key.generation=generation;
            set.push_back(d);
        }
        auto jobs=pool.begin(++serial,1,1,set);
        CHECK(jobs.size()==n);
        pressure+=n>capacity;
        unsigned repeated=0;
        for (unsigned i=0;i<n;++i)
        {
            const auto& d=set[i];
            const auto& [g,slot]=jobs[i];
            CHECK(slot<capacity && d.key==g.request.key && d.faces==g.request.faces && d.stamps==g.request.stamps);
            auto& prev=actual[slot];
            const bool hit=prev.key==d.key && prev.faces==d.faces && prev.stamps==d.stamps;
            CHECK(g.redraw==(hit ? 0u : d.faces));
            repeated+=used[slot]==serial;
            changes+=used[slot] && prev.key.lamp!=d.key.lamp;
            groups+=!hit;
            faces+=std::popcount(g.redraw);
            used[slot]=serial;
            prev=d;
        }
        CHECK(repeated==(n>capacity ? n-capacity : 0));
        aliases+=repeated;
        CHECK(pool.finish(draws(jobs)));
    }
    CHECK(serial>0);
    std::cout<<serial<<' '<<pressure<<' '<<aliases<<' '<<changes<<' '<<groups<<' '<<faces<<'\n';
}

int main(int argc,char** argv)
try
{
    if (argc==4)
    {
        replay(argv[1],unsigned(std::stoul(argv[2])),unsigned(std::stoul(argv[3])));
        return 0;
    }
    CHECK(argc==1);
    controls();
    pressure();
    cancellation();
    equivalent();
    std::cout<<"PASS resident protection, spill cycling, cancellation, completion, damage, retry and 4096 Cache comparisons\n";
    return 0;
}
catch (const std::exception& e)
{
    std::cerr<<e.what()<<'\n';
    return 1;
}
