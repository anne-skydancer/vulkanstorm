// SPDX-License-Identifier: GPL-3.0-or-later
// Host-only. Replay the indirect commands against a separate pair of
// element streams, including old offsets while copies are still in flight.
#include "../core/mesh_arena.h"
#include <iostream>
#include <set>
#include <string>

namespace
{
using namespace render::arena;
constexpr std::array<Vec4,4> quad{{{0,0,0,1},{1,0,0,1},{1,1,0,1},{0,1,0,1}}};
constexpr std::array<Index,6> faces{0,1,2,2,3,0};
constexpr std::array<Index,3> tri{0,1,2};
constexpr Mesh fullQuad{quad,faces}, oneTriangle{std::span(quad).first<3>(),tri};

void verify(bool ok, const char* text, int line)
{
    if (!ok) throw std::runtime_error(std::string(text)+" at line "+std::to_string(line));
}
#define check(condition) verify((condition),#condition,__LINE__)

template<class Error=std::logic_error,class F>
void rejects(F action)
{
    try { action(); }
    catch (const Error&) { return; }
    throw std::runtime_error("invalid admission accepted");
}

void invalid()
{
    for (auto limits : {std::array<Index,3>{0,4,1},{3,0,1},{3,3,0},
                        {UINT32_MAX,3,1},{3,3,UINT32_MAX}})
        rejects<std::invalid_argument>([&]{ StaticArena invalidArena(limits[0],limits[1],limits[2]); });
    StaticArena arena(4,6,1);
    constexpr std::array<Index,3> out{0,1,4};
    rejects<std::invalid_argument>([&]{ arena.prepare({},1,0); });
    for (Mesh bad : {Mesh{{},faces},Mesh{quad,{}},Mesh{quad,std::span(faces).first<5>()},Mesh{quad,out}})
        rejects<std::invalid_argument>([&]{ arena.prepare(std::array{fullQuad,bad},1,0); });
    rejects([&]{ arena.commit(1); });
    rejects([&]{ arena.prepare(std::array{fullQuad},0,0); });
    rejects([&]{ arena.prepare(std::array{fullQuad},1,1); });
    rejects([&]{ arena.prepare(std::array{fullQuad},1,2); });
    check(arena.prepare(std::array{fullQuad},100,95));
    rejects([&]{ arena.prepare(std::array{oneTriangle},101,96); });
    rejects([&]{ arena.commit(99); });
    arena.commit(100);
    rejects([&]{ arena.commit(100); });
    rejects([&]{ arena.prepare(std::array{fullQuad},100,99); });
    rejects([&]{ arena.prepare(std::array{fullQuad},99,98); });
    const auto* batch=arena.prepare(std::array{oneTriangle},UINT64_MAX,UINT64_MAX-1);
    check(batch && batch->compacted && batch->revisions.front()==UINT64_MAX);
    arena.commit(UINT64_MAX);
    rejects([&]{ arena.prepare(std::array{oneTriangle},1,0); });
}

void mutations()
{
    // Both first-mesh copies have independent storage. Make their lifetime
    // end before commit, then check the arena kept its own immutable bytes.
    StaticArena arena(15,21,4);
    {
        auto copy=quad;
        auto indices=faces;
        const auto* p=arena.prepare(std::array{Mesh{copy,indices},oneTriangle,fullQuad},11,4);
        copy[0][0]=42;
        indices[0]=1;
        check(p && !p->compacted && !p->hits && p->shared==1);
        check(p->vertexStart==0 && p->indexStart==0 && p->vertices[0]==quad[0] && p->indices[0]==0);
        check(p->uploadBytes()==7*16+9*4 && p->commands.size()==3);
        check(p->commands[0].baseVertex==0 && p->commands[0].firstIndex==0);
        check(p->commands[1].baseVertex==4 && p->commands[1].firstIndex==6);
        check(p->commands[2].baseVertex==0 && p->commands[2].firstIndex==0);
        check(p->revisions==std::vector<Serial>({11,11,11}));
    }
    arena.commit(11);
    auto v=quad;
    auto i=faces;
    const std::array<Mesh,5> edited{oneTriangle,fullQuad,Mesh{v,faces},Mesh{v,faces},Mesh{quad,i}};
    // Same spans, new contents. Negative zero changes bytes even though
    // numeric equality says the two positions are identical.
    v[0][0]=-0.f;
    std::swap(i[1],i[2]);
    for (int attempt=0;attempt<2;++attempt)
    {
        const auto* p=arena.prepare(edited,19,10);
        check(p && !p->compacted && p->hits==2 && p->shared==1);
        check(p->vertexStart==7 && p->indexStart==9 && p->uploadBytes()==8*16+12*4);
        check(p->commands[0].baseVertex==4 && p->commands[0].firstIndex==6);
        check(p->commands[1].baseVertex==0 && p->commands[1].firstIndex==0);
        check(p->commands[2].baseVertex==7 && p->commands[2].firstIndex==9);
        check(p->commands[3].baseVertex==7 && p->commands[3].firstIndex==9);
        check(p->commands[4].baseVertex==11 && p->commands[4].firstIndex==15);
        check(p->revisions==std::vector<Serial>({11,11,19,19,19}));
        if (!attempt)
        {
            arena.cancel();
            rejects([&]{ arena.commit(19); });
        }
        else arena.commit(19);
    }
    const auto* hit=arena.prepare(edited,50,11);
    check(hit && hit->hits==5 && !hit->shared && !hit->uploadBytes() && !hit->compacted);
    arena.commit(50); // hit-only use also extends the lifetime of this generation
    auto other=quad;
    other[1][2]=3;
    const std::array replace{edited[2],Mesh{other,faces},edited[2]};
    check(!arena.prepare(replace,88,49));
    rejects([&]{ arena.commit(88); });
    for (int attempt=0;attempt<2;++attempt)
    {
        const auto* p=arena.prepare(replace,88,50);
        check(p && p->compacted && !p->hits && p->shared==1 && p->vertexStart==0 && p->indexStart==0);
        check(p->commands[0].baseVertex==0 && p->commands[1].baseVertex==4);
        check(p->commands[2].firstIndex==0 && p->revisions==std::vector<Serial>({88,88,88}));
        if (!attempt)
        {
            arena.cancel();
            const auto* original=arena.prepare(edited,88,50);
            check(original && original->hits==5 && original->commands[2].baseVertex==7);
            arena.cancel();
        }
        else arena.commit(88);
    }
    const auto* reloaded=arena.prepare(std::array{fullQuad},90,50);
    check(reloaded && !reloaded->hits && reloaded->vertexStart==8 && reloaded->indexStart==12);
    arena.commit(90);
}

void pressure(Index vertices, Index indices, Index blocks)
{
    StaticArena arena(vertices,indices,blocks);
    std::array<std::array<Vec4,4>,9> geometry{};
    for (Index i=0;i<geometry.size();++i)
    {
        geometry[i]=quad;
        geometry[i][0][2]=float(i);
    }
    // Each run is limited to four unique quads by just one resource.
    // Independent slot model. Gaps include submissions by unrelated queues.
    std::array<Serial,9> revision{};
    std::vector<Vec4> gpuVertices;
    std::vector<Index> gpuIndices;
    Serial last=0, completed=0, serial=0;
    Index seed=77, stalls=0, overflow=0, compactions=0, commits=0;
    auto next=[&]{ return seed=1664525u*seed+1013904223u; };
    for (int frame=0;frame<500;++frame)
    {
        serial+=1+next()%900000u;
        if (next()%3==0) completed=serial-1;
        std::set<Index> requested;
        std::vector<Index> ids;
        std::vector<Mesh> input;
        const auto count=1+next()%8;
        for (Index i=0;i<count;++i)
        {
            Index id=next()%9;
            requested.insert(id);
            ids.push_back(id);
            input.push_back({geometry[id],faces});
        }
        auto all=requested;
        for (Index i=0;i<revision.size();++i) if (revision[i]) all.insert(i);
        const bool full=all.size()>4;
        const auto* p=arena.prepare(input,serial,completed);
        if (requested.size()>4 || (full && last>completed))
        {
            check(!p);
            if (requested.size()>4) ++overflow;
            else ++stalls;
            continue;
        }
        check(p && p->compacted==full && p->commands.size()==count && p->revisions.size()==count);
        if (full)
        {
            revision.fill(0);
            gpuVertices.clear();
            gpuIndices.clear();
            ++compactions;
        }
        check(p->vertexStart==gpuVertices.size() && p->indexStart==gpuIndices.size());
        gpuVertices.insert(gpuVertices.end(),p->vertices.begin(),p->vertices.end());
        gpuIndices.insert(gpuIndices.end(),p->indices.begin(),p->indices.end());
        Index hits=0, shared=0;
        for (Index n=0;n<count;++n)
        {
            const auto& cmd=p->commands[n];
            const auto id=ids[n];
            if (!revision[id]) revision[id]=serial;
            else if (revision[id]==serial) ++shared;
            else ++hits;
            check(cmd.baseInstance==n+1 && cmd.instanceCount==1 && cmd.count==6);
            check(cmd.baseVertex>=0 && p->revisions[n]==revision[id]);
            for (Index j=0;j<6;++j)
            {
                const auto local=gpuIndices.at(cmd.firstIndex+j);
                check(local==faces[j] && gpuVertices.at(Index(cmd.baseVertex)+local)==geometry[id][local]);
            }
        }
        check(p->hits==hits && p->shared==shared && p->uploadBytes()==(count-hits-shared)*(64+24));
        arena.commit(serial);
        last=serial;
        ++commits;
    }
    check(stalls && compactions && overflow && commits);
}
}

int main()
{
    try
    {
        invalid();
        mutations();
        pressure(16,60,10);
        pressure(40,24,10);
        pressure(40,60,4);
        std::cout << "PASS static arena: mutations, cancel, command replay and 1500 pressure trials\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
