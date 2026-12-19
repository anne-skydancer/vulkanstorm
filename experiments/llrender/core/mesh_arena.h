// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene_lists.h"
#include <cstddef>
#include <cstring>
#include <functional>
#include <span>
#include <string_view>

// Position layout, local U32 triangle indices. Offsets in the indexed command
// are elements, independent of the byte offsets used for copies. One pool per
// vertex layout and index type. Only immutable static streams belong here.
namespace render::arena
{
using scene::Vec4;
using scene::Index;
using Serial=std::uint64_t;
struct Mesh
{
    std::span<const Vec4> vertices;
    std::span<const Index> indices;
};
struct Indexed
{
    Index count, instanceCount, firstIndex;
    std::int32_t baseVertex;
    Index baseInstance;
};
static_assert(sizeof(Indexed)==20 && offsetof(Indexed,baseVertex)==12 &&
              offsetof(Indexed,baseInstance)==16 && sizeof(Vec4)==16);

struct Batch
{
    // One contiguous copy for newly allocated data in each stream.
    Index vertexStart{}, indexStart{}, hits{}, shared{};
    std::vector<Vec4> vertices;
    std::vector<Index> indices;
    std::vector<Indexed> commands;
    std::vector<Serial> revisions;
    bool compacted{};
    std::size_t uploadBytes() const { return vertices.size()*sizeof(Vec4)+indices.size()*sizeof(Index); }
};

// A frame can replace the source buffer, renumber its draw list or overwrite
// a range in place. The hash is only a shortlist. Reuse requires equality of
// both byte streams. A changed transform or material lives in the draw table.
class StaticArena final
{
    struct Block
    {
        std::size_t hash;
        Index vertex, index, vertices, indices;
        Serial revision;
    };
    struct Page
    {
        std::vector<Vec4> vertices;
        std::vector<Index> indices;
        std::vector<Block> blocks;
    };
    const Index maxVertices, maxIndices, maxBlocks;
    Page resident;
    Batch patch;
    std::vector<Block> fresh;
    Serial pending{}, last{};

    static std::size_t key(Mesh mesh)
    {
        const auto hash=[](auto data){
            return std::hash<std::string_view>{}({reinterpret_cast<const char*>(data.data()),data.size_bytes()});
        };
        return hash(mesh.vertices)^std::rotl(hash(mesh.indices),1);
    }
    template<class Streams>
    static const Block* find(Mesh mesh, std::size_t hash, const std::vector<Block>& blocks,
                             const Streams& data, Index v0=0, Index i0=0)
    {
        for (const auto& b:blocks)
            if (b.hash==hash && b.vertices==mesh.vertices.size() && b.indices==mesh.indices.size() &&
                !std::memcmp(data.vertices.data()+(b.vertex-v0),mesh.vertices.data(),mesh.vertices.size_bytes()) &&
                !std::memcmp(data.indices.data()+(b.index-i0),mesh.indices.data(),mesh.indices.size_bytes()))
                return &b;
        return nullptr;
    }
    bool assemble(std::span<const Mesh> input, Serial serial, bool compact)
    {
        patch.compacted=compact;
        patch.hits=patch.shared=0;
        patch.vertexStart=compact ? 0 : Index(resident.vertices.size());
        patch.indexStart=compact ? 0 : Index(resident.indices.size());
        patch.vertices.clear();
        patch.indices.clear();
        patch.commands.clear();
        patch.revisions.clear();
        fresh.clear();
        for (auto mesh:input)
        {
            const auto hash=key(mesh);
            const Block* block=compact ? nullptr : find(mesh,hash,resident.blocks,resident);
            if (block) ++patch.hits;
            else if ((block=find(mesh,hash,fresh,patch,patch.vertexStart,patch.indexStart))) ++patch.shared;
            else
            {
                const auto v=patch.vertexStart+patch.vertices.size(), i=patch.indexStart+patch.indices.size();
                if (mesh.vertices.size()>maxVertices-v || mesh.indices.size()>maxIndices-i ||
                    (compact ? 0 : resident.blocks.size())+fresh.size()>=maxBlocks) return false;
                fresh.push_back({hash,Index(v),Index(i),Index(mesh.vertices.size()),Index(mesh.indices.size()),serial});
                block=&fresh.back();
                patch.vertices.insert(patch.vertices.end(),mesh.vertices.begin(),mesh.vertices.end());
                patch.indices.insert(patch.indices.end(),mesh.indices.begin(),mesh.indices.end());
            }
            // Slot zero is a guard. Even the first indirect command must
            // select its own row, independent of the MDI call's draw ID.
            patch.commands.push_back({block->indices,1,block->index,std::int32_t(block->vertex),
                                      Index(patch.commands.size()+1)});
            patch.revisions.push_back(block->revision);
        }
        return true;
    }

public:
    StaticArena(Index vertices, Index indices, Index blocks)
        : maxVertices(vertices), maxIndices(indices), maxBlocks(blocks)
    {
        if (!vertices || vertices>INT32_MAX || !indices || !blocks || blocks>INT32_MAX)
            throw std::invalid_argument("invalid static arena limits");
        resident.vertices.reserve(vertices);
        resident.indices.reserve(indices);
        resident.blocks.reserve(blocks);
    }
    StaticArena(const StaticArena&)=delete;
    StaticArena& operator=(const StaticArena&)=delete;

    // Only the queue that owns the arena can publish a prepared batch.
    // Append-only between compactions, so earlier readers can still run.
    // If growth needs a repack, protect the entire generation until its
    // final receipt completes. A failed admission changes no live offsets.
    const Batch* prepare(std::span<const Mesh> input, Serial serial, Serial completed)
    {
        if (pending || serial<=last || completed>=serial) throw std::logic_error("static arena timeline");
        if (input.empty() || input.size()>INT32_MAX) throw std::invalid_argument("static draw count");
        for (auto mesh:input)
        {
            if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size()%3 ||
                mesh.indices.size()>INT32_MAX || mesh.vertices.size()>INT32_MAX ||
                std::any_of(mesh.indices.begin(),mesh.indices.end(),[&](Index i){return i>=mesh.vertices.size();}))
                throw std::invalid_argument("invalid static range");
        }
        if (!assemble(input,serial,false) && (last>completed || !assemble(input,serial,true))) return nullptr;
        pending=serial;
        return &patch;
    }
    void cancel() noexcept { pending=0; }
    void commit(Serial serial)
    {
        if (!pending || serial!=pending) throw std::logic_error("unprepared static submission");
        if (patch.compacted)
        {
            resident.vertices.clear();
            resident.indices.clear();
            resident.blocks.clear();
        }
        // Reserved and bounded on admission. No allocation after submission.
        resident.vertices.insert(resident.vertices.end(),patch.vertices.begin(),patch.vertices.end());
        resident.indices.insert(resident.indices.end(),patch.indices.begin(),patch.indices.end());
        resident.blocks.insert(resident.blocks.end(),fresh.begin(),fresh.end());
        last=pending;
        pending=0;
    }
};
}
