// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The decisions of the scene layer that need no viewer types, so the CI test compiles the real code:
// the content key of a face (A1) and the order in which a face changes its slice (A2).

#include "llmeshstore.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace render::scene
{
// A 128-bit non-cryptographic digest over 64-bit words (two lanes, final avalanche).
class Digest128
{
    std::uint64_t mA, mB;
    std::uint64_t mCount{};

    void word(std::uint64_t w) noexcept
    {
        mA = (mA ^ w) * 0x9e3779b97f4a7c15ull;
        mA ^= mA >> 32;
        mB = std::rotl((mB + w + 0x632be59bd9b4e019ull) * 0xc2b2ae3d27d4eb4full, 29) ^ mA;
        ++mCount;
    }

public:
    explicit constexpr Digest128(std::uint64_t seed = 0) noexcept
        : mA(0xcbf29ce484222325ull ^ seed), mB(0x84222325cbf29ce4ull + seed * 0x9e3779b97f4a7c15ull)
    {
    }

    void addBytes(const void* data, std::size_t size) noexcept
    {
        const auto* p = static_cast<const unsigned char*>(data);
        std::size_t i = 0;
        for (; i + 8 <= size; i += 8)
        {
            std::uint64_t w;
            std::memcpy(&w, p + i, 8);
            word(w);
        }
        std::uint64_t tail = 0;
        if (i < size)
        {
            std::memcpy(&tail, p + i, size - i);
        }
        word(tail ^ (std::uint64_t(size - i) << 56));
        word(size); // a stream's length is part of its content
    }

    template<class T>
    void addSpan(std::span<const T> s) noexcept
    {
        addBytes(s.data(), s.size_bytes());
    }

    void addValue(std::uint64_t v) noexcept { word(v); }

    mesh::AssetId finish() const noexcept
    {
        const auto mix = [](std::uint64_t z) noexcept
        {
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
            return z ^ (z >> 31);
        };
        const std::uint64_t f1 = mix(mA ^ mCount), f2 = mix(mB + mCount);
        mesh::AssetId out{};
        std::memcpy(out.data(), &f1, 8);
        std::memcpy(out.data() + 8, &f2, 8);
        return out;
    }
};

// What a slice stores for one face, as built for the device.
struct FaceContent
{
    std::span<const float> positions;  // 4 floats per vertex
    std::span<const float> shading;    // 12 floats per vertex (normal, tangent, uv)
    std::span<const std::uint16_t> indices;
    std::uint32_t detailBits{};        // bit pattern of the detail of the volume that built the face (never the requested LOD)
};

// A1: the key is the content and nothing else. Two faces get one key only when every stored value is equal;
// there is no revision, no sample and no requested-LOD guess in it.
inline mesh::Key contentKey(const FaceContent& c, mesh::Index face) noexcept
{
    Digest128 d(0x4d455348ull);
    d.addSpan(c.positions);
    d.addSpan(c.shading);
    d.addSpan(c.indices);
    mesh::Key key{};
    key.asset = d.finish();
    key.lod = c.detailBits;
    key.face = face;
    return key;
}

// The slice one consuming face holds.
struct FaceSlot
{
    mesh::Handle slice{};
    mesh::Key key{};
    mesh::Schema schema{};
};

enum class Bind : std::uint8_t
{
    Unchanged, // the face already holds this content
    Rebound,   // the face holds a new reference and the old one was released
    Refused,   // no room, or the upload failed: the old slice and its reference are intact
    Invalid    // the content cannot be stored: the old slice and its reference are intact
};

struct BindResult
{
    Bind result{Bind::Invalid};
    std::uint64_t bytes{}; // device bytes of a slice created by this call
    mesh::InvalidReason reason{mesh::InvalidReason::Clean}; // set when the result is Invalid
};

// A2: acquire the new slice first, release the old one after. `makeSource()` builds the Source only when no
// resident slice has this content; `upload(slice, gpu)` writes it. A refusal touches nothing.
template<class StoreT, class MakeSource, class Upload>
BindResult acquireFace(StoreT& store, FaceSlot& slot, const mesh::Key& key, const mesh::Schema& schema,
                       mesh::Index vertices, mesh::Index indices, mesh::Serial lastUse, MakeSource&& makeSource,
                       Upload&& upload)
{
    if (slot.slice && slot.key == key && slot.schema == schema && store.find(slot.slice))
    {
        return {Bind::Unchanged, 0, mesh::InvalidReason::Clean};
    }
    mesh::Slice next{};
    std::uint64_t bytes = 0;
    if (auto hit = store.acquireExisting(key, schema))
    {
        next = *hit;
    }
    else
    {
        if (!store.canFit(schema, vertices, indices))
        {
            return {Bind::Refused, 0, mesh::InvalidReason::Clean}; // nothing was built, nothing was validated
        }
        const mesh::Source src = makeSource();
        const mesh::Acquired a = store.acquire(key, src, upload);
        if (!a)
        {
            return {a.outcome == mesh::Outcome::Invalid ? Bind::Invalid : Bind::Refused, 0, a.reason};
        }
        next = a.slice;
        bytes = next.bytes();
    }
    if (slot.slice)
    {
        store.release(slot.slice, lastUse);
    }
    slot.slice = next.handle;
    slot.key = key;
    slot.schema = schema;
    return {Bind::Rebound, bytes, mesh::InvalidReason::Clean};
}
} // namespace render::scene
