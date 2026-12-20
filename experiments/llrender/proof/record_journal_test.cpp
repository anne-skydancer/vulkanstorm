// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/record_journal.h"
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace
{
using namespace render::records;
void verify(bool ok,const char* text,int line)
{
    if (!ok) throw std::runtime_error(std::string(text)+" at line "+std::to_string(line));
}
#define REQUIRE(x) verify((x),#x,__LINE__)
template<class Error=std::logic_error,class F>
void reject(F&& fn)
{
    try { fn(); }
    catch (const Error&) { return; }
    throw std::runtime_error("invalid journal operation accepted");
}

constexpr Id id(std::uint8_t n)
{
    Id out{1,2};
    out.back()=n;
    return out;
}
struct Row
{
    std::array<float,6> bounds;
    Serial look;
    bool operator==(const Row&) const = default;
};
Row row(Serial n)
{
    const auto x=static_cast<float>(n);
    return {{x,2,3,x+1,4,5},n};
}
constexpr auto same=[](const Row& a,const Row& b){ return a==b; };
constexpr auto read=[](Key k,Dirty){ return row(k.life); };
constexpr auto more=[]{return true;};
void drained(const Journal<Row>& j)
{
    const auto s=j.stats();
    REQUIRE(!s.objects && !s.pending && !s.live && !s.retired && !s.age);
}

void sweep()
{
    Journal<Row> j(4,4,4);
    std::map<Id,Row> sources;
    const auto a=j.birth(id(1)), b=j.birth(id(2)), c=j.birth(id(3));
    auto rebuild=[&](Key key,Dirty){ return sources.at(key.id); };
    for (auto k:{a,b,c}) sources[k.id]=row(k.life);
    REQUIRE(j.check(a,row(1),same)==Check::pending);
    REQUIRE(j.check({id(8),9},row(1),same)==Check::missing);
    REQUIRE(j.admit(1,3,rebuild).written==3);
    REQUIRE(j.check(a,rebuild(a,{}),same)==Check::match);
    ++sources[a.id].look; // Missed setter. The forward sweep must fail.
    REQUIRE(j.check(a,rebuild(a,{}),same)==Check::different);
    REQUIRE(!j.pending(a) && j.find(a)->look==1);
    sources.erase(b.id);  // A forward sweep alone cannot discover this.
    REQUIRE(j.dirty(a,Dirty::look));
    std::vector<Key> visited;
    auto reverse=[&](Key key,const Row& published){
        visited.push_back(key);
        REQUIRE(published==*j.find(key));
        if (!sources.count(key.id)) REQUIRE(j.death(key));
    };
    REQUIRE(j.reverse(1,reverse)==1 && visited.empty()); // pending still costs a visit
    REQUIRE(j.reverse(1,reverse)==1 && visited==std::vector<Key>{b});
    REQUIRE(!j.current(b.id) && j.pending(b));
    const auto batch=j.admit(2,2,rebuild);
    REQUIRE(batch.written==1 && batch.removed==1 && !batch.pending);
    REQUIRE(j.check(a,rebuild(a,{}),same)==Check::match);
    REQUIRE(!j.find(b) && j.stats().retired==2);
    // Erasing the cursor's object must not restart at a or skip c.
    REQUIRE(j.reverse(1,reverse)==1 && visited.back()==c);
    REQUIRE(j.reverse(8,reverse)==2 && visited.size()==4 && visited[2]==a && visited[3]==c);
    REQUIRE(j.death(a) && j.death(c));
    REQUIRE(j.admit(3,8,rebuild).removed==2);
    REQUIRE(!j.reverse(8,reverse));
    j.collect(3);
    drained(j);
}

void fifo()
{
    Journal<Row> j(4,3,4);
    const auto a=j.birth(id(4)), b=j.birth(id(2)), c=j.birth(id(1));
    reject<std::length_error>([&]{ j.birth(id(3)); });
    REQUIRE(!j.current(id(3)) && j.stats().objects==3);
    std::vector<Key> visits;
    auto record=[&](Key key,Dirty bits){
        REQUIRE(bits==Dirty::all);
        visits.push_back(key);
        return row(key.life);
    };
    REQUIRE(!j.admit(5,0,record).processed);
    unsigned permits=0;
    auto batch=j.admit(50,3,record,[&]{return ++permits==1;});
    REQUIRE(batch.deadline && batch.processed==1 && batch.pending==2);
    REQUIRE(visits.front()==a && j.stats().age==1 && j.stats().maxAge==1);
    const auto d=j.birth(id(3));
    REQUIRE(d.life==4);
    reject<std::length_error>([&]{ j.birth(id(5)); });
    reject<std::length_error>([&]{ j.death(a); });
    REQUIRE(j.current(a.id)==a && !j.pending(a));
    REQUIRE(j.dirty(c,Dirty::visibility)); // coalesce at capacity
    REQUIRE(j.admit(51,2,record).pending==1);
    REQUIRE(j.stats().maxAge==2 && !j.stats().age);
    REQUIRE(j.admit(52,1,record).written==1);
    REQUIRE(visits==std::vector<Key>({a,b,c,d}));
    REQUIRE(j.stats().peakPending==3 && j.stats().pressure==3);
    for (Dirty bits:{Dirty::look, Dirty::placement|Dirty::mesh, Dirty::mesh, Dirty::attachment})
        REQUIRE(j.dirty(b,bits));
    REQUIRE(j.stats().pending==1 && j.stats().coalesced==4);
    auto prev=j.find(b);
    batch=j.admit(53,3,[&](Key k,Dirty bits){
        REQUIRE(k==b && bits==(Dirty::look|Dirty::placement|Dirty::mesh|Dirty::attachment));
        return row(k.life);
    },more,same);
    REQUIRE(batch.unchanged==1 && !batch.written && !j.stats().retired && j.find(b)==prev);
    reject([&]{ j.admit(53,1,read); });
    reject([&]{ j.dirty(a,Dirty::none); });
    reject([&]{ j.dirty(a,Dirty(128)); });
    bool blocked=false;
    std::thread worker([&]{
        try { j.dirty(a,Dirty::skin); }
        catch (const std::logic_error&) { blocked=true; }
    });
    worker.join();
    REQUIRE(blocked && !j.stats().pending);
}

void reuse()
{
    Journal<Row> j(1,1,1);
    auto a=j.birth(id(1));
    reject([&]{ j.birth(a.id); });
    REQUIRE(!j.dirty({id(9),a.life},Dirty::skin));
    REQUIRE(!j.death({a.id,0}) && !j.pending({a.id,0}));
    REQUIRE(j.admit(1,1,read).written==1);
    REQUIRE(j.death(a) && !j.death(a));
    REQUIRE(!j.current(a.id) && !j.dirty(a,Dirty::skin));
    auto b=j.birth(a.id);
    REQUIRE(j.death(b)); // Never published, no phantom invalidation.
    auto c=j.birth(a.id);
    REQUIRE(!j.death(b) && !j.dirty(a,Dirty::mesh));
    REQUIRE(j.current(a.id)==c && j.pending(a) && j.pending(c) && !j.pending(b));
    REQUIRE(j.find(a) && !j.find(c) && j.check(a,row(1),same)==Check::stale);
    // Equal data, different lifetime. A replacement must still retire a.
    auto batch=j.admit(2,1,[&](Key key,Dirty mask){
        REQUIRE(key==c && mask==Dirty::all);
        return row(1);
    },more,same);
    REQUIRE(batch.removed==1 && batch.written==1 && !batch.unchanged);
    REQUIRE(!j.find(a) && *j.find(c)==row(1));
    const auto& old=j.retired();
    REQUIRE(old.size()==1 && old.front().key==a && old.front().frame==2);
    REQUIRE(old.front().bounds==row(1).bounds && j.stats().rejected==7);
    j.collect(1);
    REQUIRE(j.dirty(c,Dirty::mesh));
    batch=j.admit(3,1,read);
    REQUIRE(batch.pressure && batch.pending==1 && !batch.written && j.find(c)->look==1);
    REQUIRE(old.front().key==a);
    j.collect(2);
    REQUIRE(old.empty() && j.admit(4,1,read).written==1);
    REQUIRE(old.front().bounds==row(1).bounds && old.front().key==c);
    REQUIRE(j.dirty(c,Dirty::material));
    REQUIRE(j.admit(5,1,read,more,same).unchanged==1); // No retirement slot needed.
    REQUIRE(j.death(c) && j.admit(6,1,read).pressure);
    REQUIRE(j.pending(c) && *j.find(c)==row(c.life));
    j.collect(4);
    REQUIRE(j.admit(7,1,read).removed==1);
    REQUIRE(old.front().frame==7 && old.front().bounds==row(c.life).bounds);
    j.collect(6);
    REQUIRE(!old.empty());
    reject([&]{ j.collect(5); });
    j.collect(7);
    drained(j);
    auto d=j.birth(a.id);
    REQUIRE(d.life>c.life && !j.death(c));
    REQUIRE(j.death(d));
    batch=j.admit(8,1,read);
    REQUIRE(!batch.written && !batch.removed);
    drained(j);
}

void late()
{
    Journal<Row> j(4,4,4);
    const auto a=j.birth(id(1)), b=j.birth(id(2));
    REQUIRE(j.admit(1,2,read).written==2);
    REQUIRE(j.dirty(a,Dirty::skin) && j.dirty(b,Dirty::placement));
    Key replacement{}, added{};
    auto batch=j.admit(2,40,[&](Key key,Dirty bits)->std::optional<Row>{
        REQUIRE(key==a && bits==Dirty::skin);
        reject([&]{ j.admit(3,1,read); });
        REQUIRE(j.death(a));
        replacement=j.birth(a.id);
        added=j.birth(id(3));
        REQUIRE(j.dirty(b,Dirty::attachment));
        return std::nullopt; // An obsolete lookup cannot evict the newborn.
    });
    REQUIRE(batch.processed==2 && batch.deferred==2 && batch.pending==3);
    REQUIRE(j.find(a) && j.find(b) && !j.find(replacement));
    REQUIRE(j.current(a.id)==replacement && j.current(added.id)==added);
    REQUIRE(j.admit(3,1,read).written==1 && j.find(added));
    REQUIRE(j.admit(4,1,read).written==1 && j.find(replacement));
    REQUIRE(j.admit(5,1,[&](Key k,Dirty bits){
        REQUIRE(k==b && bits==(Dirty::attachment|Dirty::placement));
        REQUIRE(j.dirty(k,Dirty::look));
        return row(900);
    }).deferred==1);
    REQUIRE(*j.find(b)==row(b.life));
    reject<std::runtime_error>([&]{
        j.admit(6,1,[](Key,Dirty)->Row{throw std::runtime_error("interrupted rebuild");});
    });
    REQUIRE(j.pending(b) && *j.find(b)==row(b.life));
    batch=j.admit(7,1,[&](Key k,Dirty bits)->std::optional<Row>{
        REQUIRE(k==b && bits==(Dirty::attachment|Dirty::placement|Dirty::look));
        return std::nullopt;
    });
    REQUIRE(batch.absent==1 && batch.removed==1 && !j.find(b) && !j.current(b.id));
    REQUIRE(!j.death(b) && !j.stats().pending && j.stats().live==2);
}

// Reproduce the M5Material high water mark with both arrivals and removals.
// The log does not identify which events made up the actual backlog. Leave
// the moving object at the tail and update its bounds before every display.
void backlog(bool removals)
{
    constexpr std::size_t count=17097, budget=512;
    Journal<Row> j(262144,262144,8192);
    auto keyId=[](std::size_t n) {
        auto uid=id(static_cast<std::uint8_t>(n));
        uid[0]=static_cast<std::uint8_t>(n/256);
        return uid;
    };
    const auto mover=j.birth(keyId(0));
    Serial frame=0, position=0;
    auto snapshot=[&](Key key,Dirty){ return row(key==mover ? position : 0); };
    auto advance=[&] {
        j.collect(frame);
        const auto batch=j.admit(++frame,budget,snapshot,more,same);
        REQUIRE(!batch.pressure && !batch.deadline && !batch.deferred);
    };
    if (removals)
        for (std::size_t i=1;i<count;++i) j.birth(keyId(i));
    while (j.stats().pending) advance();
    for (std::size_t i=1;i<count;++i)
    {
        if (removals) REQUIRE(j.death(j.current(keyId(i)).value()));
        else j.birth(keyId(i));
    }

    Serial stale=0, fallback=0;
    do
    {
        ++position;
        REQUIRE(j.dirty(mover,Dirty::placement));
        advance();
        const Row source=row(position);
        const auto* published=j.find(mover);
        REQUIRE(j.current(mover.id)==mover && published);
        // Negative control. A valid key alone can retrieve old bounds.
        stale+=*published!=source;
        const bool pending=j.pending(mover);
        fallback+=pending;
        REQUIRE(j.check(mover,source,same)==(pending ? Check::pending : Check::match));
        FrameGate unit(position,7);
        unit.require(j.ready(mover)!=nullptr);
        REQUIRE(unit.accepts(position,7)==!pending);
        const auto& selected=unit.accepts(position,7) ? *j.ready(mover) : source;
        REQUIRE(selected==source);
    } while (j.stats().pending);
    REQUIRE(j.stats().peakPending==count && j.stats().maxAge==33);
    REQUIRE(position==34 && stale==33 && fallback==33);
    std::cout << (removals ? "removals" : "arrivals") << " peak=" << count
              << " missed=" << j.stats().maxAge << " stale_lookup=" << stale
              << " current_source=" << fallback << " correct=" << position << '\n';
}

void frame()
{
    Journal<Row> j(4,4,8);
    auto a=j.birth(id(1)), b=j.birth(id(2));
    REQUIRE(!j.ready(a) && !j.ready(b));
    j.admit(1,2,read);
    FrameGate unit(11,42);
    unit.require(j.ready(a) && j.ready(b));
    REQUIRE(unit.accepts(11,42) && !unit.accepts(12,42) && !unit.accepts(11,43));
    REQUIRE(j.dirty(b,Dirty::look) && !j.ready(b) && j.ready(a));
    unit.require(j.ready(a) && j.ready(b));
    REQUIRE(!unit.accepts(11,42));
    j.admit(2,2,read);
    unit.require(j.ready(a) && j.ready(b));
    REQUIRE(!unit.accepts(11,42)); // late completion cannot upgrade one pass
    FrameGate oldPose(12,43);
    oldPose.require(false);
    oldPose.require(true);
    REQUIRE(!oldPose.accepts(12,43));
    REQUIRE(j.death(b) && !j.ready(b) && j.find(b));
    auto c=j.birth(b.id);
    REQUIRE(!j.ready(b) && !j.ready(c));
    j.admit(3,2,read);
    REQUIRE(!j.ready(b) && j.ready(c));
    REQUIRE(!FrameGate(0,43).accepts(0,43));
}

// Keep an independent producer table. Repeated idle displays must process
// only changed rows, even with thousands of unrelated resident objects.
void churn()
{
    constexpr std::size_t count=4096;
    Journal<Row> j(count,count,128);
    std::array<Key,count> keys{};
    std::array<Serial,count> current{};
    auto index=[](const Id& uid){return std::size_t(uid[0])*256+uid[15];};
    for (std::size_t i=0;i<count;++i)
    {
        auto uid=id(static_cast<std::uint8_t>(i));
        uid[0]=static_cast<std::uint8_t>(i/256);
        keys[i]=j.birth(uid);
        current[i]=i;
    }
    Serial reads=0;
    auto snapshot=[&](Key key,Dirty){
        auto i=index(key.id);
        REQUIRE(keys[i]==key);
        ++reads;
        return row(current[i]);
    };
    Serial frame=0;
    auto drain=[&]{
        auto batch=j.admit(++frame,16,snapshot,more,same);
        REQUIRE(batch.processed<=16 && !batch.pressure);
        if (frame>=4) j.collect(frame-4);
    };
    while (j.stats().pending) drain();
    REQUIRE(reads==count);
    for (unsigned i=0;i<32;++i) drain();
    REQUIRE(reads==count);
    std::mt19937 rng(35877);
    for (Serial i=1;i<=32768;++i)
    {
        auto slot=rng()%count;
        auto& k=keys[slot];
        if (i%7==0)
        {
            const auto prior=k;
            REQUIRE(j.death(k));
            k=j.birth(prior.id);
            REQUIRE(!j.dirty(prior,Dirty::attachment));
        }
        else REQUIRE(j.dirty(k,Dirty::placement|Dirty::look));
        current[slot]=i+count;
        if (i%17==0) drain();
    }
    while (j.stats().pending) drain();
    for (std::size_t i=0;i<count;++i)
    {
        REQUIRE(j.check(keys[i],row(current[i]),same)==Check::match);
        REQUIRE(j.death(keys[i]));
    }
    while (j.stats().pending) drain();
    j.collect(frame);
    drained(j);
    REQUIRE(j.stats().coalesced && j.stats().rejected==32768/7);
    std::cout << "objects=" << count << " edits=32768 admissions=" << frame
              << " reads=" << reads << " coalesced=" << j.stats().coalesced
              << " stale=" << j.stats().rejected << " final_live=" << j.stats().live << '\n';
}
}

int main()
{
    reject([&]{ Journal<Row> invalid(1,1,0); });
    sweep();
    fifo();
    reuse();
    late();
    frame();
    backlog(false);
    backlog(true);
    churn();
    std::cout << "PASS record journal coverage, FIFO, pressure, lifetime, late events and retirement\n";
}
