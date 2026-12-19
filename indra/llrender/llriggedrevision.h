// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

class LLVertexBuffer;

namespace llriggedrevision
{
// Display thread only. Zero means draw without using cached bounds. A token
// covers position, weight4 and U16 indices, never materials or a skin pose.
// Keep a live buffer reference while reading its CPU streams.
std::uint64_t current(const LLVertexBuffer* vb);

namespace detail
{
using Word = std::uint32_t;
using Token = std::uint64_t;

// Byte counts for the two float4 streams and U16 indices. Pooled bytes
// have no provenance. Only complete coverage after allocation earns trust.
struct Layout
{
    Word vertices, indices, bytes, indexBytes, weights;

    bool valid() const
    {
        return vertices && vertices <= 65536 && indices && Token(indices)*2 == indexBytes &&
               weights % 16 == 0 && weights >= vertices*16 && Token(weights)+vertices*16 <= bytes;
    }
};

struct Mirror
{
    enum Phase { Idle, Mapped, Flushing };
    Token revision = 0;
    Word positions = 0, weights = 0, indices = 0;
    Phase phase = Idle;

    void map() { phase = Mapped; }
    void begin() { if (phase == Mapped) phase = Flushing; }
    Token current() const { return phase == Idle ? revision : 0; }

    // _unmapBuffer sorts and coalesces the actual uploads. Keep the
    // contiguous prefix of each stream. A hole can only cost a cache miss.
    void cover(Word& prefix, Word base, Word length, Word first, Word past)
    {
        if (past <= base || first >= base+length) return;
        revision = 0;
        if (first <= base+prefix && past > base+prefix)
            prefix = past >= base+length ? length : past-base;
    }

    bool upload(const Layout& l, bool index, Word first, Word last)
    {
        if (phase != Flushing || first > last || last >= (index ? l.indexBytes : l.bytes))
            return false;
        // The initial empty flush in each sorted region list sends no bytes.
        if (last == 0) return true;
        if (index)
            cover(indices, 0, l.indexBytes, first, last+1);
        else
        {
            cover(positions, 0, l.vertices*16, first, last+1);
            cover(weights, l.weights, l.vertices*16, first, last+1);
        }
        return true;
    }

    void finish(const Layout& l, Token& serial)
    {
        if (phase != Flushing) return;
        phase = Idle;
        if (!revision && positions == l.vertices*16 && weights == l.vertices*16 &&
            indices == l.indexBytes && serial != UINT64_MAX)
            revision = ++serial;
    }
};

// Fixed capacity, four slots per bucket. No allocation, object ownership,
// GL calls or shutdown destructor. A full bucket simply declines tracking.
// Only the display thread reads or writes the mirror. A foreign mutation
// may revoke its own key, even during teardown, without accessing a mirror.
template<std::size_t Rows = 16384>
class Table
{
    using Key = const LLVertexBuffer*;
    struct Slot
    {
        std::atomic<Key> key{nullptr};
        Mirror mirror;
    };
    Slot slots[Rows][4]{};
    Token serial = 0;

    static std::size_t row(Key key)
    {
        const auto address = reinterpret_cast<std::uintptr_t>(key);
        return ((Token(address >> 4)*0x9e3779b97f4a7c15ULL) >> 32) % Rows;
    }

public:
    void reset()
    {
        for (auto& bucket : slots)
            for (auto& s : bucket) s.key.store(nullptr);
        // Keep the serial across context resets and address reuse.
    }

    void forget(Key key)
    {
        for (auto& s : slots[row(key)])
            if (s.key.load() == key)
            {
                s.key.compare_exchange_strong(key, nullptr);
                return;
            }
    }

    void allocate(Key key, const Layout& l)
    {
        forget(key);
        if (!key || !l.valid()) return;
        for (auto& s : slots[row(key)])
            if (!s.key.load())
            {
                s.mirror = {};
                s.key.store(key);
                return;
            }
    }

    Mirror* find(Key key)
    {
        if (key)
            for (auto& s : slots[row(key)])
                if (s.key.load() == key) return &s.mirror;
        return nullptr;
    }

    void finish(Key key, const Layout& l)
    {
        if (auto* m = find(key)) m->finish(l,serial);
    }
};
}
}
