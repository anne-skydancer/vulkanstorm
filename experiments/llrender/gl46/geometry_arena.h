// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include "../../../indra/llrender/llmeshsupply.h"
#include <list>
#include <unordered_map>
#include <vector>

namespace render::gl46
{
// One layout per pair of immutable buffers. Each attribute occupies a plane
// sized for the entire page. Both host and M5 draws address the same storage.
class GeometryArena final
{
    using Word = std::uint32_t;
    using Serial = std::uint64_t;
    using Region = llmesh::Region;
    using Notify = void (*)(GLuint,GLuint) noexcept;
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
        GLuint names[2]{};
        Word layout, stride, allocated{};
        Ranges vertices, indices;
        std::vector<bool> seen;
        Page(Word mask,Word width,Word v,Word i)
            : layout(mask),stride(width),vertices(v,vertexGrain),indices(i,indexGrain),
              seen(vertices.leaves) {}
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
    Device& device;
    Notify beforeDelete;
    std::list<Page> pages;
    std::unordered_map<Serial,Lease> leases;
    Lease *head{}, *tail{};
    bool closed{};

    void release(Page& p) noexcept
    {
        if (beforeDelete) beforeDelete(p.names[0],p.names[1]);
        device.gl.DeleteBuffers(2,p.names);
        device.stats.committed-=p.bytes();
        stats.bytes-=p.bytes();
        --stats.pages;
    }

    Page* grow(Word mask,Word width,Word vertices,Word bytes)
    {
        Word v=32768, i=512u<<10;
        while (v<vertices) v*=2;
        while (i<bytes) i*=2;
        const Serial needed=Serial(v)*width+i;
        // Leave at least half the device budget available to other systems.
        const auto room=[&] {
            return pages.size()<maxPages && stats.bytes+needed<=device.budget/2 &&
                   needed<=device.budget-device.stats.committed;
        };
        // A retired but uncompleted lease still counts against its page.
        for (auto it=pages.begin();!room() && it!=pages.end();)
        {
            if (it->allocated) { ++it; continue; }
            release(*it);
            it=pages.erase(it);
        }
        if (!room()) return nullptr;
        device.admit(needed);
        auto& p=pages.emplace_back(mask,width,v,i);
        auto& gl=device.gl;
        try
        {
            gl.CreateBuffers(2,p.names);
            Device::check("geometry page names");
            gl.NamedBufferStorage(p.names[0],GLsizeiptr(v)*width,nullptr,GL_DYNAMIC_STORAGE_BIT);
            Device::check("geometry vertex storage");
            gl.NamedBufferStorage(p.names[1],i,nullptr,GL_DYNAMIC_STORAGE_BIT);
            Device::check("geometry index storage");
        }
        catch (...)
        {
            gl.DeleteBuffers(2,p.names);
            pages.pop_back();
            throw;
        }
        device.account(needed);
        ++stats.pages;
        stats.bytes+=needed;
        stats.peak=std::max(stats.peak,stats.bytes);
        return &p;
    }

public:
    struct Stats
    {
        // pages and bytes are resident. Reuse counts a repeated starting
        // vertex on the same page after completion of its previous lease.
        Serial pages{}, bytes{}, peak{}, acquired{}, retired{}, reused{}, misses{}, failures{}, live{};
    } stats;

    explicit GeometryArena(Device& d,Notify notify=nullptr) : device(d),beforeDelete(notify) {}
    GeometryArena(const GeometryArena&)=delete;
    GeometryArena& operator=(const GeometryArena&)=delete;

    void begin()
    {
        device.owner();
        if (closed) throw std::logic_error("closed geometry arena");
        // Bound catch-up after a teleport. A delayed reclamation may force
        // a host allocation but never forces a CPU wait for GPU progress.
        const auto done=device.timeline.completed();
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

    bool acquire(Region& out,Word layout,Word stride,Word vertexCount,Word indexBytes)
    {
        device.owner();
        if (closed || !layout || !stride || stride%4 || stride>256 ||
            !vertexCount || vertexCount>maxVertices || !indexBytes || indexBytes>maxIndexBytes)
        {
            ++stats.misses;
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
            if (!chosen) { ++stats.misses; return false; }
            auto& p=*chosen;
            // Allocate the last potentially throwing metadata before taking
            // either range. Device IDs never alias another arena's leases.
            const auto token=device.nextId++;
            auto& lease=leases.try_emplace(token).first->second;
            lease.page=chosen;
            lease.token=token;
            lease.vertices=p.vertices.take(vertexCount);
            lease.indices=p.indices.take(indexBytes);
            ++p.allocated;
            const Word slot=lease.vertices.first/vertexGrain;
            stats.reused+=p.seen[slot];
            p.seen[slot]=true;
            ++stats.acquired;
            ++stats.live;
            out={device.epoch,token,p.names[0],p.names[1],lease.vertices.first,
                 lease.indices.first,p.vertices.capacity,p.indices.capacity,layout};
            return true;
        }
        catch (...) { ++stats.failures; return false; }
    }

    void retire(const Region& r) noexcept
    {
        // Owner-only. Foreign releases cannot advance or mutate the queue.
        if (std::this_thread::get_id()!=device.thread) return;
        try
        {
            device.owner();
            const auto it=leases.find(r.token);
            if (closed || r.epoch!=device.epoch || it==leases.end())
            {
                ++stats.failures;
                return;
            }
            auto& l=it->second;
            const auto& p=*l.page;
            if (l.serial || r.layout!=p.layout || r.vertices!=p.names[0] || r.indices!=p.names[1] ||
                r.baseVertex!=l.vertices.first || r.indexOffset!=l.indices.first ||
                r.vertexCapacity!=p.vertices.capacity || r.indexCapacity!=p.indices.capacity)
            {
                ++stats.failures;
                return;
            }
            // Host draws can follow the last M5 draw. Protect the current
            // queue submission even if no M5 command referenced this lease.
            l.serial=device.timeline.next();
            if (tail) tail->next=&l;
            else head=&l;
            tail=&l;
            ++stats.retired;
            --stats.live;
        }
        catch (...) { ++stats.failures; }
    }

    // Final teardown after the display has stopped submitting. A release
    // between frames can name an as-yet unsubmitted serial. It is never
    // recycled here. GL holds storage until its remaining users finish.
    void close()
    {
        if (closed) return;
        device.owner();
        if (device.timeline.completed()!=device.timeline.submitted())
            throw std::logic_error("geometry arena still in flight");
        for (auto& p:pages) release(p);
        pages.clear();
        leases.clear();
        head=tail=nullptr;
        closed=true;
    }
};
}
