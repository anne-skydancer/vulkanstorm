// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "mesh_packet.h"
#include <list>

class LLViewerFetchedTexture;

namespace render_extract
{
// The display thread owns this source. Nothing in it is a packet token.
// Only baseSamples copies referenced values into a packet, after its TE
// and PBR identity checks. Copy the returned bytes before the next upload.
void armSwatches() noexcept;
void stopSwatches() noexcept;
const Bytes* uploadedSwatch(const LLViewerFetchedTexture& image) noexcept;
void observeSwatchUpload(LLViewerFetchedTexture& image, bool uploaded) noexcept;

// CPU-side metadata of one completed upload. Never serialized.
struct SwatchRevision
{
    Word name;
    int discard, width, height, channels;
    bool operator==(const SwatchRevision&) const = default;
};

// The session can see more textures than one sample admits. Keep at most
// 128 MiB of owned pixels across the most recently uploaded or used assets.
template<class Asset, size_t Capacity = (128u<<20)/swatchBytes>
class SwatchCache
{
    static_assert(Capacity > 0);
    struct Entry
    {
        SwatchRevision revision;
        Bytes pixels;
        typename std::list<Asset>::iterator position;
    };
    std::list<Asset> order;
    std::map<Asset, Entry> entries;

public:
    SwatchCache() = default;
    SwatchCache(const SwatchCache&) = delete;
    SwatchCache& operator=(const SwatchCache&) = delete;

    void clear()
    {
        entries.clear();
        order.clear();
    }

    void forget(const Asset& id)
    {
        auto it = entries.find(id);
        if (it != entries.end())
        {
            order.erase(it->second.position);
            entries.erase(it);
        }
    }

    template<class ReadRevision>
    const Bytes* find(const Asset& id, ReadRevision read)
    {
        // A pending worker upload has already retired this key. In that
        // case do not even read the GL object's changing CPU metadata.
        auto it = entries.find(id);
        if (it == entries.end()) return nullptr;
        const auto& entry = it->second;
        if (entry.revision != read())
        {
            forget(id);
            return nullptr;
        }
        order.splice(order.end(), order, entry.position);
        return &entry.pixels;
    }

    // Sample the centre of each cell, preserving bottom-left row order.
    // The sample is diagnostic. A thumbnail cannot certify fine cutouts.
    void replace(const Asset& id, SwatchRevision revision, const std::uint8_t* src, int length)
    {
        forget(id);
        const auto [name,discard,w,h,n] = revision;
        if (!src || !name || discard<0 || w<=0 || h<=0 || w>65535 || h>65535 ||
            (n!=3 && n!=4) || std::int64_t(w)*h*n>length) return;
        if (entries.size() == Capacity) forget(order.front());
        Bytes pixels(swatchBytes);
        for (Word y=0;y<swatchSide;++y)
        {
            const Word v=(2*y+1)*h/(2*swatchSide);
            for (Word x=0;x<swatchSide;++x)
            {
                const Word u=(2*x+1)*w/(2*swatchSide);
                const auto* in = src+(v*w+u)*n;
                auto* out = pixels.data()+4*(y*swatchSide+x);
                out[0]=in[0]; out[1]=in[1]; out[2]=in[2]; out[3]=n==4 ? in[3] : 255;
            }
        }
        auto pos = order.insert(order.end(),id);
        entries.emplace(id,Entry{revision,std::move(pixels),pos});
    }
};
} // namespace render_extract
