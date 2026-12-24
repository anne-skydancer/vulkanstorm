// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// CPU-only admission for indexed, skinned local-shadow draws. No GL objects,
// no ownership of viewer buffers and no change to GPU vertex arithmetic.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <vector>

namespace llshadowranges
{
constexpr unsigned maxJoints = 110;
constexpr unsigned block = 1024 * 3; // original triangle order, measured in indices
using Vec = std::array<float,3>;

// Reject outliers before arithmetic, even on a fast-math build. This also
// bounds intermediate products and excludes NaN and infinity.
inline bool bounded(float x)
{
    return (std::bit_cast<std::uint32_t>(x) & 0x7fffffffu) <= 0x49800000u; // 2^20
}

struct Box
{
    Vec lo, hi;
    void include(const float* p)
    {
        for (unsigned i=0; i<3; ++i)
        {
            lo[i]=std::min(lo[i],p[i]);
            hi[i]=std::max(hi[i],p[i]);
        }
    }
};

class Face
{
    struct Plane
    {
        float a[4]{};
        float roundoff[4]{};
    };
    Plane planes[4]{};
    bool valid = false;
public:
    // The four lateral half spaces of the *guarded* projection. Independent
    // of near/far clipping, depth clamp, reversed Z and polygon offset.
    Face(const float* view, const float* projection)
    {
        for (unsigned i=0; i<16; ++i)
            if (!bounded(view[i]) || !bounded(projection[i])) return;
        for (unsigned k=0; k<4; ++k)
        {
            auto& p=planes[k];
            for (unsigned i=0; i<4; ++i)
                for (unsigned j=0; j<4; ++j)
                {
                    const float w=projection[j*4+3], v=projection[j*4+k/2];
                    p.a[i]+=(w+(k%2 ? -v : v))*view[i*4+j];
                    p.roundoff[i]+=(std::abs(w)+std::abs(v))*std::abs(view[i*4+j]);
                }
        }
        valid=true;
    }

    bool outside(const Box& box, const Vec& magnitude) const
    {
        if (!valid) return false;
        for (const Plane& p:planes)
        {
            float support=p.a[3], scale=p.roundoff[3];
            for (unsigned i=0; i<3; ++i)
            {
                support+=p.a[i]*(p.a[i]<0 ? box.lo[i] : box.hi[i]);
                // GPU computes (view * skin) * position. Even when the
                // world position and a plane coefficient both cancel, the
                // unfactored products still contribute rounding error.
                scale+=p.roundoff[i]*magnitude[i];
            }
            // Include both projection rows before subtraction. A point on
            // an edge, including a cube seam, belongs to both neighbors.
            if (support < -64.f*std::numeric_limits<float>::epsilon()*(1.f+scale)) return true;
        }
        return false;
    }
};

struct JointBox
{
    Box box;
    unsigned joint;
};
struct Segment
{
    unsigned end;
    Box world;
    Vec magnitude;
};

struct Range
{
    std::vector<JointBox> bones;
    std::vector<Segment> segments;
    std::uint64_t used=0, posed=0;
    std::uintptr_t palette=0;
    unsigned required=0;

    // Consume only indexed vertices. Stored positions have already received
    // the bind shape. The fractional parts match objectSkinV.glsl. Reject
    // malformed or denormal totals rather than assuming a joint-zero weight.
    bool build(unsigned count, unsigned vertices, const float* xyz, const float* weights,
               const std::uint16_t* indices)
    {
        segments.reserve((count-1)/block+1);
        std::array<unsigned,maxJoints> slot{};
        for (unsigned start=0; start<count; start+=block)
        {
            const unsigned last=start+std::min(block,count-start);
            const auto base=bones.size();
            // A vertex contributes to this block's bounds exactly once
            // unless evicted by a collision. A miss just repeats the work.
            std::array<unsigned,256> recent{};
            for (unsigned i=start; i<last; ++i)
            {
                const unsigned vertex=indices[i];
                if (vertex>=vertices) return false;
                auto& cached=recent[vertex%recent.size()];
                if (cached==vertex+1) continue;
                cached=vertex+1;
                const float* p=xyz+4*vertex;
                const float* w=weights+4*vertex;
                if (!bounded(p[0]) || !bounded(p[1]) || !bounded(p[2])) return false;
                float sum=0;
                for (unsigned a=0; a<4; ++a)
                {
                    if (!bounded(w[a]) || w[a]<0 || w[a]>=float(maxJoints)) return false;
                    const auto joint=unsigned(w[a]);
                    required=std::max(required,joint+1);
                    const float fraction=w[a]-float(joint);
                    if (fraction==0) continue;
                    sum+=fraction;
                    if (slot[joint]<=base)
                    {
                        const Vec point={p[0],p[1],p[2]};
                        bones.push_back({{point,point},joint});
                        slot[joint]=unsigned(bones.size());
                    }
                    else bones[slot[joint]-1].box.include(p);
                }
                if (sum<1.e-6f) return false;
            }
            segments.push_back({unsigned(bones.size()),{},{}});
        }
        return true;
    }

    bool pose(const float* matrices, unsigned joints)
    {
        if (segments.empty() || required>joints || joints>maxJoints) return false;
        // A zero-weight joint can still be fetched by the shader.
        for (unsigned i=0; i<required*12; ++i)
            if (!bounded(matrices[i])) return false;
        unsigned next=0;
        for (auto& s:segments)
        {
            const unsigned first=next;
            for (; next<s.end; ++next)
            {
                const auto& b=bones[next];
                const float* m=matrices+12*b.joint;
                for (unsigned a=0; a<3; ++a)
                {
                    // Column-major xyz columns, translation in their w lanes.
                    float lo=m[4*a+3], hi=lo, mag=std::abs(lo);
                    for (unsigned j=0; j<3; ++j)
                    {
                        const float x=m[4*j+a]*b.box.lo[j], y=m[4*j+a]*b.box.hi[j];
                        lo+=std::min(x,y);
                        hi+=std::max(x,y);
                        mag+=std::max(std::abs(x),std::abs(y));
                    }
                    // Shader normalizes four nonnegative weights. Their convex
                    // combination lies inside the union's enclosing box.
                    // Keep the full absolute product sum for the clip test.
                    s.magnitude[a]=next==first ? mag : std::max(s.magnitude[a],mag);
                    s.world.lo[a]=next==first ? lo : std::min(s.world.lo[a],lo);
                    s.world.hi[a]=next==first ? hi : std::max(s.world.hi[a],hi);
                }
            }
        }
        return true;
    }
};

struct Meter
{
    std::uint64_t draws=0, input=0, skipped=0, omitted=0, fallback=0;
    std::uint64_t builds=0, poses=0, hits=0, deferred=0, spans=0;
};

class Pool
{
    struct Key
    {
        std::uint64_t revision;
        unsigned first,count;
        bool operator==(const Key&) const = default;
    };
    struct Hash
    {
        std::size_t operator()(const Key& k) const
        {
            return std::size_t(k.revision*0x9e3779b97f4a7c15ull ^ k.first*0x85ebca6bu ^ k.count);
        }
    };
    std::unordered_map<Key,Range,Hash> entries;
    std::uint64_t epoch=0;
    std::size_t bytes=0;
    unsigned pending=0;
    static constexpr std::size_t cap=64u<<20;
    static std::size_t footprint(const Range& r)
    {
        return sizeof(Range)+sizeof(Key)+64+r.bones.capacity()*sizeof(JointBox)+r.segments.capacity()*sizeof(Segment);
    }

public:
    Meter meter;
    void begin()
    {
        ++epoch;
        pending=2u<<20; // cap cold indexed reads per update. Excess simply draws.
        if (epoch%64==0)
        {
            for (auto it=entries.begin(); it!=entries.end(); )
                if (epoch-it->second.used>2)
                {
                    bytes-=footprint(it->second);
                    it=entries.erase(it);
                }
                else ++it;
        }
    }

    template<class View, class Emit>
    void select(std::uint64_t revision, unsigned first, unsigned count, unsigned vertices,
                const float* positions, const float* weights, const std::uint16_t* indices,
                const float* palette, unsigned joints, const View& face, Emit emit)
    {
        ++meter.draws;
        meter.input+=count/3;
        const auto pass=[&] { ++meter.fallback; ++meter.spans; emit(first,count); };
        if (!epoch || !revision || !count || count%3 || count>(2u<<20) || !positions ||
            !weights || !indices || !palette || !vertices || !joints ||
            first>std::numeric_limits<unsigned>::max()-count) return pass();
        const Key key{revision,first,count};
        auto it=entries.find(key);
        if (it==entries.end())
        {
            if (pending<count || bytes>=cap)
            {
                ++meter.deferred;
                return pass();
            }
            pending-=count;
            ++meter.builds;
            it=entries.try_emplace(key).first;
            auto& range=it->second;
            if (!range.build(count,vertices,positions,weights,indices+first)) range=Range{};
            bytes+=footprint(range);
        }
        auto& range=it->second;
        range.used=epoch;
        const auto identity=reinterpret_cast<std::uintptr_t>(palette);
        if (range.posed!=epoch || range.palette!=identity)
        {
            range.posed=0;
            if (!range.pose(palette,joints)) return pass();
            range.palette=identity;
            range.posed=epoch;
            ++meter.poses;
        }
        else ++meter.hits;

        unsigned offset=0, start=0;
        bool any=false;
        const auto flush=[&] {
            if (start<offset)
            {
                any=true;
                ++meter.spans;
                emit(first+start,offset-start);
            }
        };
        for (const auto& segment:range.segments)
        {
            const unsigned n=std::min(block,count-offset);
            if (face.outside(segment.world,segment.magnitude))
            {
                flush();
                start=offset+n;
                meter.skipped+=n/3;
            }
            offset+=n;
        }
        flush();
        meter.omitted+=!any;
    }
};
}
