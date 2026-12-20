// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "mesh_arena.h"
#include "resources.h"
#include <compare>
#include <thread>

// One display owner, one ordered device timeline. Geometry is long-lived.
// The transient UploadRing is reserved for records, palettes and commands.
namespace render::mesh
{
using arena::Serial;
using arena::Index;
using Asset = std::array<std::uint8_t,16>;
struct Key
{
    Asset asset;
    Index lod, face;
    auto operator<=>(const Key&) const = default;
};
struct Schema
{
    Index indexBytes;
    bool weighted, original;
    bool positionsOnly{false};
    auto operator<=>(const Schema&) const = default;

    // Each stream has its own byte limit. The largest stride determines
    // how many vertices fit at a shared baseVertex on this page.
    Index vertexCapacity(Index limit) const noexcept { return limit/(positionsOnly ? 16u : 48u); }
};

// Parallel vertex streams share one baseVertex. Position, shading and
// optional weights have strides 16, 48 and 16 bytes. Rigged planar UVs
// also need the pre-bind position and normal (32 bytes). The local
// index stream keeps its source width and an independent firstIndex.
struct Source
{
    std::span<const float> positions, shading, weights;
    std::span<const std::uint16_t> narrow;
    std::span<const std::uint32_t> wide;
    std::span<const float> original{};
};
struct Slice
{
    Handle handle;
    Serial revision;
    Schema schema;
    Index page, vertex, index, vertices, indices;
    scene::Vec3 low, high;

    Serial bytes() const noexcept
    {
        const auto stride=schema.positionsOnly ? 16 : 64 + (schema.weighted ? 16 : 0) + (schema.original ? 32 : 0);
        return Serial(vertices)*stride + Serial(indices)*schema.indexBytes;
    }
    arena::Indexed command(Index baseInstance, Index instances=1) const
    {
        if (!instances || !baseInstance || instances-1 > UINT32_MAX-baseInstance)
            throw std::invalid_argument("invalid mesh placement range");
        return {indices,instances,index,static_cast<std::int32_t>(vertex),baseInstance};
    }
};
struct Stats
{
    Serial live{}, retired{}, usedBytes{}, pages{}, peakBytes{}, uploads{}, hits{};
};

inline constexpr Index pageBytes=16*1024*1024;

// Each free list is sorted and coalesced. With n live or retiring
// allocations at most n+1 gaps exist. Pre-reserve this bound on growth
// so cancellation and fence completion can always return a range.
class Ranges
{
    struct Gap { Index begin, size; };
    std::vector<Gap> gaps;
public:
    explicit Ranges(Index capacity) : gaps{{0,capacity}} {}
    auto fit(Index count)
    {
        return std::find_if(gaps.begin(),gaps.end(),[count](Gap g){return g.size>=count;});
    }
    bool fits(Index count) { return fit(count)!=gaps.end(); }
    void reserve(std::size_t n)
    {
        if (gaps.capacity()<n) gaps.reserve(std::max(n,gaps.capacity()*2));
    }
    Index take(Index count) noexcept
    {
        auto g=fit(count);
        Index pos=g->begin;
        g->begin+=count;
        g->size-=count;
        if (!g->size) gaps.erase(g);
        return pos;
    }
    void give(Index start, Index size) noexcept
    {
        auto next=std::lower_bound(gaps.begin(),gaps.end(),start,[](Gap g,Index n){return g.begin<n;});
        if (next!=gaps.end() && start+size==next->begin)
        {
            size+=next->size;
            next=gaps.erase(next);
        }
        if (next!=gaps.begin() && next[-1].begin+next[-1].size==start)
            next[-1].size+=size;
        else
            gaps.insert(next,Gap{start,size});
    }
};

class Store final
{
    struct Page
    {
        Schema schema;
        Ranges vertices, indices;
        Index count{};
        Page(Schema s,Index limit) : schema(s),vertices(s.vertexCapacity(limit)),indices(limit/s.indexBytes) {}
        bool fits(const Slice& s)
        {
            return schema==s.schema && vertices.fits(s.vertices) && indices.fits(s.indices);
        }
        void claim(Slice& s)
        {
            vertices.reserve(count+2);
            indices.reserve(count+2);
            s.vertex=vertices.take(s.vertices);
            s.index=indices.take(s.indices);
            ++count;
        }
    };
    struct Block
    {
        Slice slice{};
        Serial last{};
        std::vector<std::byte> comparison;
    };
    struct Retirement { Slice slice; Serial last; };
    using Table=std::map<std::pair<Key,Schema>,Block>;
    Table table;
    std::map<Serial,Table::iterator> handles;
    std::vector<Retirement> retired;
    std::vector<std::optional<Page>> pages;
    const std::thread::id thread=std::this_thread::get_id();
    const Serial epoch;
    const Index maxPages, limit;
    const bool compare;
    Serial issued{}, latest{}, completed{};
    Stats counters;
    bool publishing{};

    void owner() const
    {
        if (std::this_thread::get_id()!=thread || publishing)
            throw std::logic_error("wrong mesh owner or reentrant publication");
    }
    Table::iterator lookup(Handle handle) const
    {
        owner();
        auto it=handles.find(handle.id);
        if (handle.epoch!=epoch || it==handles.end())
            throw std::logic_error("nonresident mesh handle");
        return it->second;
    }
    static void validate(const Source& src,Slice& s)
    {
        const auto finite=[](float f){return std::isfinite(f);};
        for (auto stream:{src.positions,src.shading,src.weights,src.original})
            if (!std::all_of(stream.begin(),stream.end(),finite))
                throw std::invalid_argument("nonfinite mesh");
        auto outside=[&](Index i){return i>=s.vertices;};
        if (std::any_of(src.narrow.begin(),src.narrow.end(),outside) ||
            std::any_of(src.wide.begin(),src.wide.end(),outside))
            throw std::invalid_argument("non-local mesh index");
        for (Index i=0;i<s.vertices;++i)
        {
            for (Index k=0;k<3;++k)
            {
                const auto p=src.positions[4*i+k];
                s.low[k]=i ? std::min(p,s.low[k]) : p;
                s.high[k]=i ? std::max(p,s.high[k]) : p;
            }
            if (s.schema.weighted)
            {
                bool active=false;
                for (auto f:src.weights.subspan(i*4,4))
                {
                    // The decoded ordinal is a byte. A palette may be
                    // shorter. Match the viewer's clamp in the shader.
                    if (f<0 || f>=256) throw std::invalid_argument("invalid packed joint");
                    active|=f!=std::floor(f);
                }
                if (!active) throw std::invalid_argument("empty mesh influences");
            }
        }
    }
    static void checkBytes(Block& block,const Source& s,bool copy)
    {
        if (copy) block.comparison.resize(std::size_t(block.slice.bytes()));
        auto ptr=block.comparison.data();
        for (auto stream:{std::as_bytes(s.positions),std::as_bytes(s.shading),std::as_bytes(s.weights),
                          std::as_bytes(s.narrow),std::as_bytes(s.wide),std::as_bytes(s.original)})
            if (!stream.empty())
            {
                if (copy) std::memcpy(ptr,stream.data(),stream.size());
                else if (std::memcmp(ptr,stream.data(),stream.size()))
                    throw std::logic_error("different mesh bytes under the same identity");
                ptr+=stream.size();
            }
    }
    // Page ids are reusable only once the last allocation has drained.
    bool allocate(Slice& s)
    {
        Index free=UINT32_MAX;
        for (Index i=0;i<pages.size();++i)
        {
            if (!pages[i]) free=std::min(free,i);
            else if (pages[i]->fits(s))
            {
                s.page=i;
                pages[i]->claim(s);
                return true;
            }
        }
        if (free==UINT32_MAX)
        {
            if (pages.size()>=maxPages) return false;
            free=Index(pages.size());
            pages.emplace_back();
        }
        Page page(s.schema,limit);
        s.page=free;
        page.claim(s);
        pages[free].emplace(std::move(page));
        ++counters.pages;
        return true;
    }
    void release(const Slice& s) noexcept
    {
        auto& page=*pages[s.page];
        page.vertices.give(s.vertex,s.vertices);
        page.indices.give(s.index,s.indices);
        if (--page.count==0)
        {
            pages[s.page].reset();
            --counters.pages;
        }
        counters.usedBytes-=s.bytes();
    }
    void reserveRetirement()
    {
        if (retired.size()==retired.capacity()) retired.reserve(2*retired.size()+1);
    }
    void retire(const Block& b) noexcept
    {
        handles.erase(b.slice.handle.id);
        if (b.last>completed) retired.push_back({b.slice,b.last});
        else release(b.slice);
    }

public:
    // The device supplies a distinct nonzero epoch for each store lifetime.
    Store(Serial deviceEpoch,Index pageCount,bool verifyBytes=false,Index bytesPerStream=pageBytes)
        : epoch(deviceEpoch),maxPages(pageCount),limit(bytesPerStream),compare(verifyBytes)
    {
        if (!epoch || !pageCount || limit<48 || limit>pageBytes)
            throw std::invalid_argument("invalid mesh store dimensions");
    }
    Store(const Store&)=delete;
    Store& operator=(const Store&)=delete;

    // Upload must finish all copies on the same queue, without issuing
    // draws. Throw to roll back. Metadata, comparison data and retirement
    // capacity are fully allocated before the first copy. A pressure miss
    // returns nullopt and leaves the previous complete revision current.
    template<class Upload>
    std::optional<Slice> put(Key key,Serial revision,const Source& src,Upload&& upload)
    {
        return publish(key,revision,src,false,upload);
    }

    // Solid depth consumers can publish positions before shading streams
    // exist. The distinct schema keeps this slice out of lit draw lookups.
    template<class Upload>
    std::optional<Slice> putPositions(Key key,Serial revision,std::span<const float> positions,
                                      std::span<const std::uint16_t> indices,Upload&& upload)
    {
        return publish(key,revision,Source{positions,{},{},indices,{}},true,upload);
    }

private:
    template<class Upload>
    std::optional<Slice> publish(Key key,Serial revision,const Source& src,bool positionsOnly,Upload& upload)
    {
        owner();
        const Schema schema{src.wide.empty()?2u:4u,!src.weights.empty(),!src.original.empty(),positionsOnly};
        const auto n=src.positions.size()/4;
        const auto k=src.wide.empty()?src.narrow.size():src.wide.size();
        if (!revision || !n || src.positions.size()%4 || n>schema.vertexCapacity(limit) ||
            (positionsOnly ? !src.shading.empty() : n*12!=src.shading.size()) ||
            (schema.weighted && n*4!=src.weights.size()) ||
            (schema.original && (!schema.weighted || n*8!=src.original.size())) ||
            src.narrow.empty()==src.wide.empty() || k%3 || k>limit/schema.indexBytes ||
            (schema.indexBytes==2 && n>65536))
            throw std::invalid_argument("invalid mesh stream shape");
        const auto id=std::pair{key,schema};
        auto it=table.find(id);
        const bool replacing=it!=table.end();
        if (replacing)
        {
            auto& prev=it->second;
            if (revision<prev.slice.revision) throw std::logic_error("obsolete mesh revision");
            if (revision==prev.slice.revision)
            {
                if (n!=prev.slice.vertices || k!=prev.slice.indices)
                    throw std::logic_error("different mesh counts under the same identity");
                if (compare) checkBytes(prev,src,false);
                ++counters.hits;
                return prev.slice;
            }
            if (prev.last>completed) reserveRetirement();
        }
        if (issued==UINT64_MAX) throw std::overflow_error("mesh generation exhausted");
        Block next{{{epoch,issued+1},revision,schema,0,0,0,Index(n),Index(k),{},{}},0,{}};
        validate(src,next.slice);
        if (compare) checkBytes(next,src,true);
        if (!allocate(next.slice)) return std::nullopt;
        ++issued;
        counters.usedBytes+=next.slice.bytes();
        try
        {
            if (!replacing) it=table.try_emplace(id).first;
            handles.emplace(issued,it);
            publishing=true;
            upload(std::as_const(next.slice));
            publishing=false;
        }
        catch (...)
        {
            publishing=false;
            handles.erase(issued);
            if (!replacing && it!=table.end()) table.erase(it);
            release(next.slice);
            throw;
        }
        counters.peakBytes=std::max(counters.peakBytes,counters.usedBytes);
        if (replacing) retire(it->second);
        it->second=std::move(next);
        ++counters.uploads;
        return it->second.slice;
    }

public:
    Slice get(Handle handle) const { return lookup(handle)->second.slice; }

    // Pin each submitted read before any replacement or removal can run.
    // Repeated reads at one serial are legal. Only the owner turns polled
    // timeline completions into reusable ranges.
    void touch(Handle handle,Serial serial)
    {
        auto& b=lookup(handle)->second;
        if (serial<=completed || serial<latest) throw std::logic_error("mesh reader timeline");
        latest=b.last=serial;
    }
    void remove(Handle handle)
    {
        auto it=lookup(handle);
        if (it->second.last>completed) reserveRetirement();
        retire(it->second);
        table.erase(it);
    }
    void collect(Serial done)
    {
        owner();
        if (done<completed) throw std::logic_error("mesh completion regressed");
        completed=done;
        std::erase_if(retired,[&](const Retirement& r){
            if (r.last>done) return false;
            release(r.slice);
            return true;
        });
    }
    Stats stats() const
    {
        owner();
        auto out=counters;
        out.live=table.size();
        out.retired=retired.size();
        return out;
    }
};
} // namespace render::mesh
