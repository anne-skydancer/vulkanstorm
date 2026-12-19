// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/newview/llshadowmotion.h"
#include <cmath>
#include <cstdlib>
#include <iostream>

class LLViewerObject {};

namespace
{
using namespace llshadowmotion;
using Source = DirtySource;
constexpr Aabb here{{0,1,2},{2,3,4}}, away{{10,1,2},{12,3,4}};

#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << "motion_test.cpp:" << __LINE__ << " failed " #condition "\n"; \
    std::exit(EXIT_FAILURE); } } while (false)

// Exercise the actual journal and DirtyList. Only the viewer snapshot and
// object identities are synthetic. Bytes model independent, exact state fields.
struct Fixture
{
    Journal<int> journal;
    DirtyList out;
    LLViewerObject root, other;
    Aabb extent = here;
    std::uint8_t bridge=1, rotation=0, material=0, sitter=1;
    bool valid=true, empty=false;
    unsigned inspections=0, bytes=0;

    bool event(Source source, bool onBridge, const Aabb& box)
    {
        if (journal.defer(1,&root,box,source,onBridge,SeatScope::forced==&root,ParentScope::fromAvatar))
            return true;
        out.push(box,Cause::Edit,source);
        return false;
    }

    void parent(const Aabb& box)
    {
        ParentScope avatar(true);
        ParentScope child(false);
        CHECK(event(Source::Move,false,box));
    }

    void force(const Aabb& box)
    {
        SeatScope seat(&root);
        { SeatScope nested(&other); CHECK(SeatScope::forced==&other); }
        CHECK(event(Source::Move,true,box));
    }

    void paired(const Aabb& box=here)
    {
        parent(box);
        force(box);
        CHECK(!SeatScope::forced && !ParentScope::fromAvatar);
        CHECK(event(Source::Partition,true,box));
    }

    const std::vector<DirtyBox>& finish(unsigned examined, unsigned stable)
    {
        inspections=0;
        journal.finish(out,[&](int id, const LLViewerObject* expected,
                               std::vector<std::uint8_t>& state, Aabb& bounds, bool ordinary) {
            ++inspections;
            bounds=extent;
            if (!empty) state={bridge,rotation,material,sitter};
            if (bytes) state.resize(bytes);
            return id==1 && expected==&root && valid && (sitter!=0)!=ordinary;
        });
        CHECK(journal.sample.examined==examined);
        CHECK(journal.sample.stable==stable);
        CHECK(journal.sample.discarded.size()==stable);
        if (stable) CHECK(identical(journal.sample.discarded.front().box,extent));
        const auto& dirty=out.swapForApply();
        CHECK(!out.everything());
        return dirty;
    }

    void frame(bool stable)
    {
        paired(extent);
        const auto& dirty=finish(1,stable);
        CHECK(stable ? dirty.empty() : dirty.size()==1 && identical(dirty.front().box,extent));
    }
};

void stationary()
{
    Fixture f;
    for (int i=0; i<200; ++i) f.frame(i!=0);
    // An identical independent notification must survive even when the
    // deferred notifications are stationary. Exercise both insertion orders.
    for (auto source : {Source::Move,Source::Geometry,Source::Texture,Source::Shape,
                        Source::Rebuild,Source::Mesh,Source::Server,Source::Global})
    {
        for (bool first : {true,false})
        {
            if (first) f.paired();
            CHECK(!f.event(source,true,here));
            if (!first) f.paired();
            const auto& dirty=f.finish(1,1);
            CHECK(dirty.size()==1 && dirty.front().source==source && dirty.front().cause==Cause::Edit);
        }
    }
    CHECK(!f.event(Source::Partition,true,here)); // before any forced bridge move
    f.paired();
    CHECK(!f.event(Source::Partition,true,here)); // second, independent bridge update
    CHECK(!f.event(Source::Partition,false,here)); // ordinary root partition
    CHECK(f.finish(1,1).size()==1);
    CHECK(!f.journal.defer(1,nullptr,here,Source::Move,true,true,true));
}

void transitions()
{
    Fixture f;
    f.frame(false);
    f.frame(true);
    ++f.rotation; // Same AABB, different silhouette.
    f.frame(false);
    f.frame(true);
    ++f.material;
    f.frame(false);
    ++f.bridge;
    f.frame(false);
    f.frame(true);
    f.sitter=0; // stand, then sit again
    f.frame(false);
    f.sitter=1;
    f.frame(false);
    f.frame(true);
    for (auto* flag : {&f.valid,&f.empty})
    {
        *flag=!*flag;
        f.frame(false);
        *flag=!*flag;
        f.frame(false); // regain trust
        f.frame(true);
    }
    CHECK(f.finish(0,0).empty()); // missed interval
    f.frame(false);
    f.frame(true);
    f.parent(here);
    CHECK(!f.event(Source::Partition,true,here)); // no forced move
    CHECK(!f.finish(1,0).empty() && !f.inspections);
    f.frame(false);
    f.force(here);
    CHECK(!f.finish(1,0).empty() && !f.inspections); // no partition
    f.frame(false);
    f.paired();
    CHECK(f.journal.defer(1,&f.other,here,Source::Move,false,false,true));
    CHECK(!f.finish(1,0).empty() && !f.inspections); // ID reused within frame
    f.frame(false);
    f.frame(true);
    f.journal.reset();
    CHECK(f.journal.sample.discarded.empty());
    f.frame(false);
}

void footprints()
{
    Fixture f;
    f.frame(false);
    for (const auto& dest : {away,here})
    {
        // First move reports only the old extent, second only the new one.
        f.paired(here);
        const auto old=f.extent;
        f.extent=dest;
        const auto& dirty=f.finish(1,0);
        CHECK(dirty.size()==2 && identical(dirty[0].box,old) && identical(dirty[1].box,dest));
        f.frame(true);
    }
    auto transient=here;
    transient.hi[2]=std::nextafter(transient.hi[2],5.f);
    f.paired();
    f.parent(transient); // even a one-ULP excursion breaks equality
    const auto& dirty=f.finish(1,0);
    CHECK(dirty.size()==3 && identical(dirty[1].box,transient));
    f.frame(true);
    f.extent.lo[0]=-0.f;
    f.paired(f.extent);
    CHECK(f.finish(1,0).size()==1); // bitwise difference, though DirtyList coalesces +/-0
    f.frame(true);

    f.paired(f.extent);
    f.journal.cancel(f.out);
    f.out.translatePending(10,0,0);
    {
        SeatScope forced(&f.root);
        CHECK(!f.event(Source::Move,true,here));
    }
    const auto& shifted=f.finish(0,0);
    CHECK(shifted.size()==2 && identical(shifted[0].box,away) && identical(shifted[1].box,here));
    f.extent=away;
    f.frame(false);
    f.frame(true);
    f.paired(here);
    f.journal.cancel(f.out);
    f.out.translatePending(10,0,0);
    const auto& moved=f.finish(0,0);
    CHECK(moved.size()==2 && moved[0].box.lo[0]==away.lo[0]+10 && identical(moved[1].box,away));
}

void unforced()
{
    Fixture f;
    f.sitter=0;
    const auto move=[&]() { return f.journal.defer(1,&f.root,f.extent,Source::Move,true,false,false,true); };
    const auto pair=[&]() { CHECK(move()); CHECK(f.event(Source::Partition,true,f.extent)); };
    CHECK(!f.journal.defer(1,&f.root,here,Source::Move,false,false,false,true));
    pair();
    CHECK(f.finish(1,0).size()==1);
    for (int i=1;i<200;++i)
    {
        pair();
        CHECK(f.finish(1,1).empty());
        CHECK(f.journal.sample.ordinaryStable==1);
    }
    ++f.rotation;
    pair();
    CHECK(f.finish(1,0).size()==1);
    pair();
    CHECK(!f.event(Source::Geometry,true,here));
    CHECK(f.finish(1,1).size()==1);
    pair();
    f.extent=away;
    CHECK(f.finish(1,0).size()==2);
    pair();
    CHECK(!move());
    CHECK(!f.finish(1,0).empty() && !f.inspections);
    pair();
    f.force(away);
    CHECK(!f.finish(1,0).empty() && !f.inspections);
    pair();
    f.sitter=1;
    CHECK(!f.finish(1,0).empty());
    f.bytes=70000;
    f.frame(false);
    f.frame(true);
    CHECK(f.journal.sample.largeStable==1);
    f.bytes=Journal<int>::maxSnapshot+1;
    f.frame(false);
    CHECK(f.journal.sample.capacity==1);
    f.bytes=70000;
    f.frame(false);
    f.frame(true);
}

void streams()
{
    std::uint8_t positions[64]={};
    std::uint16_t indices[3]={1,2,3};
    std::vector<std::uint8_t> bytes;
    const auto capture=[&](size_t limit) {
        bytes.clear();
        return opaqueStream(bytes,limit,positions,sizeof(positions),0,
            reinterpret_cast<const std::uint8_t*>(indices),sizeof(indices),1,3,0,3);
    };
    CHECK(capture(54));
    const auto original=bytes;
    CHECK(!capture(53));
    ++positions[21];
    CHECK(capture(54) && bytes!=original);
    --positions[21];
    std::swap(indices[0],indices[2]);
    CHECK(capture(54) && bytes!=original);
    indices[2]=0;
    CHECK(!capture(54));
    indices[2]=4;
    CHECK(!capture(54));
}

void saturation()
{
    {
        Fixture f;
        for (int frame=0; frame<2; ++frame)
        {
            for (int i=0; i<10; ++i)
            {
                CHECK(f.journal.defer(i,&f.root,here,Source::Move,true,true,false));
                CHECK(f.journal.defer(i,&f.root,here,Source::Partition,true,false,false));
            }
            f.journal.finish(f.out,[](int,const LLViewerObject*,auto& state,Aabb& bounds,bool) {
                bounds=here;
                state.resize(Journal<int>::maxSnapshot);
                return true;
            });
            const auto& s=f.journal.sample;
            CHECK(s.inspected<=8 && s.capacity>=2 && s.capacity+s.inspected==10);
            CHECK(s.stable==(frame ? s.inspected : 0));
            CHECK(!f.out.swapForApply().empty());
        }
    }
    for (bool manyIds : {false,true})
    {
        Fixture f;
        f.frame(false);
        f.paired();
        const size_t extra=manyIds ? 1024-1 : DirtyList::kMaxPending-3;
        for (size_t i=0;i<extra;++i)
            CHECK(f.journal.defer(manyIds ? int(i)+2 : 1,&f.root,here,Source::Move,false,false,true));
        CHECK(!f.journal.defer(1025,&f.other,away,Source::Move,false,false,true));
        f.out.push(away,Cause::Edit,Source::Move);
        const auto& dirty=f.finish(manyIds ? 1024 : 1,0);
        CHECK(!f.inspections && dirty.size()==2 && identical(dirty[0].box,away) && identical(dirty[1].box,here));
        f.frame(false);
        f.frame(true);
    }
}
}

int main()
{
    stationary();
    transitions();
    footprints();
    unforced();
    streams();
    saturation();
    std::cout << "Motion journal passed, 199 of 200 stationary frames suppressed for seats and ordinary bridges\n";
}
