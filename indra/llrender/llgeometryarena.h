// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llmeshsupply.h"
#include <algorithm>
#include <list>
#include <unordered_map>
#include <vector>

namespace llgeometry::gl46
{
// One layout per pair of immutable buffers. Each attribute occupies a plane
// sized for the entire page. Both host and device draws address the same storage.
template<class Storage>
class GeometryArena final
{
    using Word = std::uint32_t;
    using Serial = std::uint64_t;
    using Region = llmesh::Region;
    struct Span { Word first, size; };

    // Each node contains the largest available power-of-two span below it.
    // Once a page exists, a split or merge never allocates and cannot fail.
    class Ranges
    {
        std::vector<Word> largest;
        void update(Word node,Word size) noexcept
        {
            while (node>1)
            {
                const Word a=largest[node], b=largest[node^1u];
                node/=2;
                size*=2;
                largest[node]=a+b==size ? size : std::max(a,b);
            }
        }
    public:
        const Word capacity, leaves;
        Ranges(Word units,Word grain)
            : largest(2*(units/grain)),capacity(units),leaves(units/grain)
        {
            for (Word i=1;i<=leaves;i*=2)
                std::fill_n(largest.data()+i,i,units/i);
        }
        bool fits(Word n) const noexcept { return largest[1]>=n; }
        Span take(Word n) noexcept
        {
            Word node=1, size=capacity, first=0;
            while (node<leaves && size/2>=n)
            {
                node*=2;
                size/=2;
                if (largest[node]<n) { ++node; first+=size; }
            }
            largest[node]=0;
            update(node,size);
            return {first,size};
        }
        void give(Span s) noexcept
        {
            const Word node=(capacity+s.first)/s.size;
            largest[node]=s.size;
            update(node,s.size);
        }
    };
    static constexpr Word vertexGrain=16, indexGrain=64;
    static constexpr Word maxVertices=262144, maxIndexBytes=4u<<20;
    static constexpr std::size_t maxPages=192;
    struct Page
    {
        Word names[2]{};
        Word layout, stride, allocated{};
        Ranges vertices, indices;
        Page(Word mask,Word width,Word v,Word i)
            : layout(mask),stride(width),vertices(v,vertexGrain),indices(i,indexGrain) {}
        Serial bytes() const noexcept { return Serial(stride)*vertices.capacity+indices.capacity; }
    };
    // unordered_map references survive rehash. Retire only links existing
    // leases, so a failed allocation cannot lose an outstanding receipt.
    struct Lease
    {
        Page* page{};
        Span vertices{}, indices{};
        Serial token{}, serial{};
        Lease* next{};
    };
    Storage& storage;
    Serial nextId = 1;
    const Serial budget;
    Serial resident{};
    std::list<Page> pages;
    std::unordered_map<Serial,Lease> leases;
    Lease *head{}, *tail{};

    void release(Page& p) noexcept
    {
        storage.dropPage(p.names[0],p.names[1]);
        resident-=p.bytes();
    }

    Page* grow(Word mask,Word width,Word vertices,Word bytes)
    {
        Word v=32768, i=512u<<10;
        while (v<vertices) v*=2;
        while (i<bytes) i*=2;
        const Serial needed=Serial(v)*width+i;
        const auto room=[&] {
            return pages.size()<maxPages && resident+needed<=budget;
        };
        // A retired but uncompleted lease still counts against its page.
        for (auto it=pages.begin();!room() && it!=pages.end();)
        {
            if (it->allocated) { ++it; continue; }
            release(*it);
            it=pages.erase(it);
        }
        if (!room()) return nullptr;
        auto& p=pages.emplace_back(mask,width,v,i);
        if (!storage.createPage(p.names, v*width, i))
        {
            pages.pop_back();
            return nullptr;
        }
        resident+=needed;
        return &p;
    }

public:
    explicit GeometryArena(Storage& backingStorage, Serial limit)
        : storage(backingStorage), budget(limit) {}
    GeometryArena(const GeometryArena&)=delete;
    GeometryArena& operator=(const GeometryArena&)=delete;

    Serial bytes() const noexcept { return resident; }

    void reclaim(Serial done) noexcept
    {
        // Bound catch-up after a teleport. A delayed reclamation may force
        // a host allocation but never forces a CPU wait for GPU progress.
        for (Word n=0;n<4096 && head && head->serial<=done;++n)
        {
            auto* old=head;
            head=old->next;
            if (!head) tail=nullptr;
            old->page->vertices.give(old->vertices);
            old->page->indices.give(old->indices);
            --old->page->allocated;
            const auto token=old->token;
            leases.erase(token);
        }
    }

    bool acquire(Region& out,Serial epoch,Word layout,Word stride,Word vertexCount,Word indexBytes) noexcept
    {
        if (!epoch || !nextId || !layout || !stride || stride%4 || stride>256 ||
            !vertexCount || vertexCount>maxVertices || !indexBytes || indexBytes>maxIndexBytes)
        {
            return false;
        }
        try
        {
            Page* chosen=nullptr;
            for (auto& p:pages)
                if (p.layout==layout && p.stride==stride &&
                    p.vertices.fits(vertexCount) && p.indices.fits(indexBytes))
                {
                    chosen=&p;
                    break;
                }
            if (!chosen) chosen=grow(layout,stride,vertexCount,indexBytes);
            if (!chosen) return false;
            auto& p=*chosen;
            // Allocate the last potentially throwing metadata before taking
            // either range. Tokens are local to the owning device epoch.
            const auto token=nextId++;
            auto& lease=leases.try_emplace(token).first->second;
            lease.page=chosen;
            lease.token=token;
            lease.vertices=p.vertices.take(vertexCount);
            lease.indices=p.indices.take(indexBytes);
            ++p.allocated;
            out={epoch,token,p.names[0],p.names[1],lease.vertices.first,
                 lease.indices.first,p.vertices.capacity,p.indices.capacity,layout};
            return true;
        }
        catch (...) { return false; }
    }

    // The host can still issue a draw after the last device submission.
    // Always retire against the next presentation fence.
    bool retire(const Region& r, Serial epoch, Serial next) noexcept
    {
        const auto it=leases.find(r.token);
        if (!next || r.epoch!=epoch || it==leases.end()) return false;
        auto& l=it->second;
        const auto& p=*l.page;
        if (l.serial || r.layout!=p.layout || r.vertices!=p.names[0] || r.indices!=p.names[1] ||
            r.baseVertex!=l.vertices.first || r.indexOffset!=l.indices.first ||
            r.vertexCapacity!=p.vertices.capacity || r.indexCapacity!=p.indices.capacity)
            return false;
        l.serial=next;
        if (tail) tail->next=&l;
        else head=&l;
        tail=&l;
        return true;
    }

    // Final teardown never recycles a range. GL retains pending uses of
    // a deleted object until the commands referencing it complete.
    void close() noexcept
    {
        for (auto& p:pages) release(p);
        pages.clear();
        leases.clear();
        head=tail=nullptr;
    }
};
}
