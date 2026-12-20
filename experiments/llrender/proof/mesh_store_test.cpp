// SPDX-License-Identifier: GPL-3.0-or-later
// Tiny page limits force splits, pressure and reuse on every run.
#include "../core/mesh_store.h"
#include <iostream>
#include <random>
#include <string>

namespace
{
using namespace render::mesh;
void verify(bool ok,const char* text,int line)
{
    if (!ok) throw std::runtime_error(std::string(text)+" at line "+std::to_string(line));
}
#define check(x) verify((x),#x,__LINE__)

template<class F> void reject(F fn)
{
    try { fn(); }
    catch (const std::logic_error&) { return; }
    throw std::runtime_error("invalid mesh admission accepted");
}
constexpr std::array<float,12> pos{1,2,3,1, -3,7,5,1, 0,1,-1,1};
constexpr std::array<float,36> shade{};
constexpr std::array<std::uint16_t,3> tri{0,1,2};
constexpr std::array<std::uint32_t,3> wide{2,1,0};
constexpr std::array<float,12> weights{1.5f,0,0,0, 109.9f,0,0,0, 138.5f,0,0,0};
constexpr Source source{pos,shade,{},{tri},{}};
constexpr Key base{{1,2,3},0,7};
constexpr auto copy=[](const Slice&){};
void empty(const Store& s)
{
    auto a=s.stats();
    check(!a.live && !a.retired && !a.usedBytes && !a.pages);
}

void identity()
{
    Store s(1,4,true);
    auto first=s.put(base,1,source,copy).value();
    check(first.low==render::scene::Vec3({-3,1,-1}) && first.high==render::scene::Vec3({1,7,5}));
    auto hit=s.put(base,1,source,[](auto&){throw std::runtime_error("duplicate upload");});
    check(hit->handle==first.handle && s.stats().hits==1);
    auto moved=pos;
    moved[8]=-0.f; // numeric equality does not imply identical bytes
    reject([&]{ s.put(base,1,{moved,shade,{},tri,{}},copy); });
    std::vector<Slice> all{first};
    for (int i=0;i<3;++i)
    {
        Key key=base;
        if (i==0) ++key.asset[15];
        if (i==1) ++key.lod;
        if (i==2) ++key.face;
        all.push_back(s.put(key,1,source,copy).value());
    }
    all.push_back(s.put(base,1,{pos,shade,weights,tri,{}},copy).value());
    all.push_back(s.put(base,1,{pos,shade,{},{},wide},copy).value());
    std::array<float,24> original{};
    all.push_back(s.put(base,1,{pos,shade,weights,tri,{},original},copy).value());
    check(all.back().bytes()==3*112+6);
    original[1]=1;
    reject([&]{ s.put(base,1,{pos,shade,weights,tri,{},original},copy); });
    check(s.stats().live==7 && s.stats().pages==4 && s.stats().uploads==7);
    auto cmd=all[2].command(12,2);
    check(cmd.baseInstance==12 && cmd.instanceCount==2 && cmd.firstIndex==6 && cmd.baseVertex==6);
    reject([&]{ first.command(UINT32_MAX,2); });
    reject([&]{ first.command(0); });
    Store other(2,1);
    auto foreign=other.put(base,1,source,copy).value();
    reject([&]{ s.remove(foreign.handle); });
    other.remove(foreign.handle);
    bool wrongThread=false;
    std::thread worker([&]{
        try { s.get(first.handle); }
        catch (const std::logic_error&) { wrongThread=true; }
    });
    worker.join();
    check(wrongThread);
    for (auto& v:all) s.remove(v.handle);
    empty(s);
}

void lifecycle()
{
    Store s(11,1,true,6*48);
    auto old=s.put(base,1,source,copy).value();
    s.touch(old.handle,1);
    s.touch(old.handle,3);
    Slice failed{};
    reject([&]{ s.put(base,2,source,[&](auto& tentative){
        failed=tentative;
        s.remove(old.handle); // forbid publication re-entry and roll back
    }); });
    check(s.stats().live==1 && s.stats().usedBytes==old.bytes());
    check(s.get(old.handle).revision==1);
    auto current=s.put(base,2,source,copy).value();
    check(current.vertex==failed.vertex && current.handle!=failed.handle);
    reject([&]{ s.remove(failed.handle); });
    reject([&]{ s.put(base,1,source,copy); });
    reject([&]{ s.get(old.handle); });
    reject([&]{ s.touch(old.handle,4); });
    reject([&]{ s.touch(current.handle,2); });
    s.touch(current.handle,3);
    s.touch(current.handle,5);
    s.collect(2);
    check(s.stats().retired==1 && s.stats().usedBytes==2*old.bytes());
    check(!s.put(base,3,source,copy)); // still full
    check(s.get(current.handle).revision==2);
    reject([&]{ s.collect(1); });
    s.collect(3);
    auto newer=s.put(base,3,source,copy).value();
    check(newer.vertex==old.vertex && newer.index==old.index);
    s.touch(newer.handle,6);
    s.remove(newer.handle);
    reject([&]{ s.remove(newer.handle); });
    check(s.stats().retired==2 && !s.stats().live);
    check(!s.put(base,4,source,copy));
    s.collect(5);
    check(s.stats().retired==1 && s.stats().usedBytes==newer.bytes());
    s.collect(6);
    empty(s);
    check(s.stats().peakBytes==2*old.bytes());
    auto reused=s.put(base,4,{pos,shade,weights,{},wide},copy).value();
    check(reused.schema.weighted && reused.page==old.page);
    reject([&]{ s.touch(reused.handle,6); });
    s.remove(reused.handle);
    reject([&]{ s.put(base,5,source,[](auto&){throw std::logic_error("failed upload");}); });
    empty(s);
}

void invalid()
{
    reject([]{ Store s(0,1); });
    reject([]{ Store s(2,0); });
    Store s(3,1,true,144);
    auto broken=pos;
    broken[2]=std::numeric_limits<float>::quiet_NaN();
    std::array<std::uint16_t,3> bad{1,2,3}, point{};
    std::array<float,12> emptyPose{};
    reject([&]{ s.put(base,0,source,copy); });
    for (Source badSource:{Source{},Source{broken,shade,{},tri,{}},Source{pos,shade,{},bad,{}},
                           Source{pos,shade,{},tri,wide},Source{pos,shade,emptyPose,tri,{}},
                           Source{pos,shade,{},std::span(tri).first(2),{}},
                           Source{pos,std::span(shade).first(12),{},tri,{}}})
        reject([&]{ s.put(base,1,badSource,copy); });
    empty(s);
    auto tiny=s.put(base,1,{std::span(pos).first(4),std::span(shade).first(12),{},point,{}},copy);
    check(tiny && tiny->vertices==1 && tiny->indices==3);
    s.remove(tiny->handle);
    empty(s);
}

void solidDepth()
{
    // At 144 bytes per stream a full page holds one triangle and a
    // position-only page holds three. Both consumers share the asset.
    Store s(17,2,true,144);
    auto depth=s.putPositions(base,1,pos,tri,copy).value();
    check(depth.schema.positionsOnly && depth.schema.indexBytes==2 &&
          !depth.schema.weighted && !depth.schema.original && depth.bytes()==54);
    reject([&]{ s.put(base,1,{pos,{},{},tri,{}},copy); });
    auto full=s.put(base,1,source,copy).value();
    check(!full.schema.positionsOnly && full.bytes()==198 && full.handle!=depth.handle &&
          full.page!=depth.page && full.low==depth.low && full.high==depth.high);
    auto cached=s.putPositions(base,1,pos,tri,[](auto&){throw std::runtime_error("duplicate depth upload");});
    check(cached->handle==depth.handle && s.stats().hits==1 && s.stats().uploads==2);
    auto changed=pos;
    changed[1]+=1.f;
    auto reversed=tri;
    std::swap(reversed[1],reversed[2]);
    reject([&]{ s.putPositions(base,1,changed,tri,copy); });
    reject([&]{ s.putPositions(base,1,pos,reversed,copy); });

    s.touch(depth.handle,1);
    auto second=s.putPositions(base,2,changed,tri,copy).value();
    reject([&]{ s.get(depth.handle); });
    reject([&]{ s.putPositions(base,1,pos,tri,copy); });
    s.touch(second.handle,2);
    auto third=s.putPositions(base,3,pos,reversed,copy).value();
    check(third.page==depth.page && third.command(1).baseVertex==6 && third.command(1).firstIndex==6);
    s.touch(third.handle,3);
    check(s.stats().retired==2 && s.stats().usedBytes==3*depth.bytes()+full.bytes());
    check(!s.putPositions(base,4,pos,tri,copy));
    check(s.get(third.handle).revision==3 && s.get(full.handle).revision==1);
    s.collect(1);
    auto reused=s.putPositions(base,4,pos,tri,copy).value();
    check(reused.vertex==depth.vertex && reused.index==depth.index && reused.handle!=depth.handle);
    reject([&]{ s.touch(depth.handle,4); });
    s.remove(reused.handle);
    reject([&]{ s.get(reused.handle); });
    s.collect(2);
    check(s.stats().pages==2 && s.stats().retired==1 && s.stats().usedBytes==full.bytes()+third.bytes());
    s.collect(3);
    check(s.stats().pages==1 && s.get(full.handle).revision==1);
    auto wider=s.put(base,1,{pos,shade,{},{},wide},copy).value();
    check(wider.page==depth.page && !wider.schema.positionsOnly && wider.schema.indexBytes==4);
    s.remove(wider.handle);
    s.remove(full.handle);
    empty(s);
}

void invalidDepth()
{
    Store s(18,1,true,48);
    std::array<float,16> large{};
    std::array<std::uint16_t,27> many{};
    std::array<std::uint16_t,3> outside{0,1,3};
    auto invalid=pos;
    invalid[3]=std::numeric_limits<float>::infinity();
    reject([&]{ s.putPositions(base,0,pos,tri,copy); });
    reject([&]{ s.putPositions(base,1,{},tri,copy); });
    reject([&]{ s.putPositions(base,1,std::span(pos).first(11),tri,copy); });
    reject([&]{ s.putPositions(base,1,large,tri,copy); });
    reject([&]{ s.putPositions(base,1,invalid,tri,copy); });
    reject([&]{ s.putPositions(base,1,pos,{},copy); });
    reject([&]{ s.putPositions(base,1,pos,std::span(tri).first(2),copy); });
    reject([&]{ s.putPositions(base,1,pos,outside,copy); });
    reject([&]{ s.putPositions(base,1,pos,many,copy); });
    reject([&]{ s.putPositions(base,1,pos,tri,[](auto&){throw std::logic_error("failed upload");}); });
    empty(s);
}

// Keep a second, independent copy of each physical address space. A
// replacement may only write free cells. Every retired cell must still
// contain its original allocation id when its final reader completes.
void churn()
{
    constexpr Index pages=3, bytes=1536;
    struct Mirror
    {
        std::array<Serial,bytes/48> vertex{};
        std::array<Serial,bytes/2> index{};
    };
    std::array<Mirror,pages> mirror{};
    Serial occupied=0;
    auto overwrite=[&](const Slice& r,bool free){
        auto& m=mirror.at(r.page);
        auto stamp=[&](auto& cells,Index start,Index size){
            for (Index i=start;i<start+size;++i)
            {
                check(cells.at(i)==(free?r.handle.id:0));
                cells[i]=free?0:r.handle.id;
            }
        };
        stamp(m.vertex,r.vertex,r.vertices);
        stamp(m.index,r.index,r.indices);
        if (free) occupied-=r.bytes(); else occupied+=r.bytes();
    };
    struct Reader { Slice slice; Serial last; };
    std::array<std::optional<Reader>,32> current{};
    std::vector<Reader> pending;
    Serial done=0, blocked=0, live=0;
    Store s(88,pages,true,bytes);
    auto discard=[&](const Reader& old){
        if (old.last<=done) overwrite(old.slice,true);
        else pending.push_back(old);
        --live;
    };
    auto advance=[&](Serial serial){
        done=serial;
        s.collect(done);
        std::erase_if(pending,[&](const Reader& r){
            if (r.last>done) return false;
            overwrite(r.slice,true);
            return true;
        });
    };
    std::mt19937 rng(35119);
    constexpr Serial steps=32768;
    for (Serial serial=1;serial<=steps;++serial)
    {
        if (serial%9==0 && serial>18) advance(serial-18);
        const Index i=Index(rng()%current.size());
        auto& slot=current[i];
        if (slot && rng()%3==0)
        {
            s.remove(slot->slice.handle);
            discard(*slot);
            slot.reset();
        }
        else
        {
            const Index n=Index(1+rng()%11), k=Index(3*(1+rng()%107));
            std::vector<float> p(4*n), attrib(12*n);
            std::vector<std::uint16_t> idx(k);
            p[0]=float(serial);
            for (auto& index:idx) index=std::uint16_t(rng()%n);
            auto result=s.put({base.asset,1,i},serial,{p,attrib,{},idx,{}},
                              [&](const Slice& r){overwrite(r,false);});
            if (result)
            {
                if (slot) discard(*slot);
                slot=Reader{*result,serial};
                ++live;
            }
            else ++blocked;
            if (slot)
            {
                // Failed replacement must leave the previous slice usable.
                s.touch(slot->slice.handle,serial);
                slot->last=serial;
            }
        }
        auto stats=s.stats();
        check(stats.usedBytes==occupied && stats.live==live && stats.retired==pending.size());
    }
    for (const auto& slot:current)
        if (slot)
        {
            s.remove(slot->slice.handle);
            discard(*slot);
        }
    advance(steps);
    empty(s);
    check(!occupied && !live && pending.empty() && blocked && s.stats().uploads>1000);
    std::cout << "steps=" << steps << " uploads=" << s.stats().uploads
              << " pressure=" << blocked << " peak_bytes=" << s.stats().peakBytes
              << " final_bytes=" << s.stats().usedBytes << '\n';
}
}
int main()
{
    identity();
    lifecycle();
    invalid();
    solidDepth();
    invalidDepth();
    churn();
    std::cout << "PASS mesh store identity, solid depth, atomic replacement, pressure, fence retirement and schema reuse\n";
}
