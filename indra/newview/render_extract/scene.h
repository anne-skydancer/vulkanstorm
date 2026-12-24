// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Values only. No viewer headers, GPU handles, object addresses or user strings.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <future>
#include <limits>
#include <map>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace render_extract
{
using Word = std::uint32_t;
using Real3 = std::array<float, 3>;
using Real4 = std::array<float, 4>;
using Bytes = std::vector<std::uint8_t>;

struct Key
{
    Word slot = 0, generation = 0;
    bool operator==(const Key&) const = default;
};

// Tokens are private to the producer. Absence from a complete sample ends a life.
template<class Token>
class Ids
{
    struct Entry { Key key; Word last; };
    std::map<Token, Entry> entries;
public:
    Key touch(const Token& token, Word tick)
    {
        if (!tick || entries.size() >= UINT32_MAX) throw std::overflow_error("id space");
        auto [it, fresh] = entries.try_emplace(token, Entry{{static_cast<Word>(entries.size()+1), 1}, tick});
        auto& e = it->second;
        if (!fresh && e.last > tick) throw std::logic_error("stale frame");
        if (tick - e.last > 1 && !++e.key.generation) throw std::overflow_error("generation");
        e.last = tick;
        return e.key;
    }
};

enum Policy : Word
{
    Enabled = 1, Hidden = 2, Hud = 4, Attached = 8, Rigged = 16, Avatar = 32,
    Impostor = 64, Control = 128, BoundsUnknown = 256, Light = 512,
    Projector = 1024, Eligible = 2048, PoseUnknown = 4096, Incomplete = 8192
};

struct Transform { Real3 position{}; Real4 rotation{0,0,0,1}; Real3 scale{1,1,1}; };
struct Joint { int index = -1, parent = -1; Transform local; };
struct Face
{
    Word pool = 0, vertices = 0, indices = 0, texture = 0;
    int mip = -1;
    // family 0 unknown, 1 legacy, 2 legacy material, 3 PBR. alpha 3 means unresolved.
    Word family = 0, alpha = 3, flags = 0;
    float cutoff = 0, glow = 0;
    Real4 base{1,1,1,1};
    Real3 emissive{};
    float metallic = 0, roughness = 1;
    std::array<float, 5> uv{1,1,0,0,0};
};
struct Emitter
{
    Real3 color{}, cone{};
    float radius = 0, falloff = 0;
    Word cookie = 0;
};
struct Object
{
    Key key, skeleton;
    Word visibleStamp = 0, nearby = 0; // excluded from caster identity
    Word flags = 0, type = 0;
    int lod = 0;
    Real3 low{}, high{};
    Transform trs;
    Emitter light;
    std::vector<Face> faces;
    std::vector<Joint> pose;
};
struct View
{
    Word camera = 0, flags = 0;
    Real3 eye{}, at{}, left{}, up{};
    float fov = 0, aspect = 0, nearPlane = 0, farPlane = 0;
    std::vector<Word> mask;
};
struct Widget
{
    int depth, x, y, width, height; // parent-relative draw order, no text
};
struct Sample
{
    Word tick = 0, world = 0, width = 0, height = 0;
    std::array<double, 3> origin{};
    std::vector<View> views;
    std::vector<Object> objects;
    std::vector<Widget> ui;
};

class Encoder
{
    template<class T> void real(T f)
    {
        using Bits = std::conditional_t<sizeof(T)==4, Word, std::uint64_t>;
        static_assert(std::numeric_limits<T>::is_iec559);
        constexpr Bits sign = Bits{1} << (8 * sizeof(T) - 1);
        constexpr Bits exponent = std::bit_cast<Bits>(std::numeric_limits<T>::infinity());
        auto b = std::bit_cast<Bits>(f);
        // Floating-point optimizations can preserve -0 in a numerical zero test.
        // The wire contract uses exact bits, including preservation of subnormals.
        if ((b & exponent) == exponent) throw std::domain_error("nonfinite scene");
        if (b == sign) b = 0;
        for (size_t i = 0; i < sizeof(T); ++i) bytes.push_back(static_cast<std::uint8_t>(b >> (i*8)));
    }
public:
    Bytes bytes;
    void put(Word v)
    {
        for (int i = 0; i < 32; i += 8) bytes.push_back(static_cast<std::uint8_t>(v >> i));
    }
    void put(int v) { put(std::bit_cast<Word>(v)); }
    void put(float v) { real(v); }
    void put(double v) { real(v); }
    void put(Key k) { put(k.slot); put(k.generation); }
    template<class T, size_t N> void put(const std::array<T, N>& a) { for (auto v : a) put(v); }
    void put(const Transform& t) { put(t.position); put(t.rotation); put(t.scale); }
    template<class... Ts> void fields(const Ts&... args) { (put(args), ...); }
    void count(size_t n)
    {
        if (n > UINT32_MAX) throw std::length_error("scene size");
        put(static_cast<Word>(n));
    }
    void object(const Object& o)
    {
        if (!o.key.slot || !o.key.generation) throw std::logic_error("invalid id");
        for (int i=0; i<3; ++i) if (o.low[i] > o.high[i]) throw std::domain_error("reversed bounds");
        fields(o.key, o.visibleStamp, o.nearby, o.flags, o.type, o.lod, o.skeleton, o.low, o.high, o.trs);
        if (o.flags & Light)
            fields(o.light.color, o.light.cone, o.light.radius, o.light.falloff, o.light.cookie);
        count(o.faces.size());
        for (auto& f : o.faces)
        {
            if (f.family > 3 || f.alpha > 3) throw std::domain_error("invalid material");
            fields(f.pool, f.vertices, f.indices, f.texture, f.mip, f.family, f.alpha, f.flags,
                   f.cutoff, f.glow, f.base, f.emissive, f.metallic, f.roughness, f.uv);
        }
        count(o.pose.size());
        for (auto& j : o.pose) fields(j.index, j.parent, j.local);
    }
};

// Deterministic fan-in. Workers never touch the live scene or reorder ordered spans.
inline Bytes encode(Sample sample, unsigned jobs)
{
    if (!sample.tick || !sample.width || !sample.height || !jobs || jobs > 8)
        throw std::invalid_argument("invalid frame or jobs");
    Encoder e;
    e.fields(0x5053314du, 1u, sample.tick, sample.world, sample.width, sample.height, sample.origin);
    e.count(sample.views.size());
    for (auto& v : sample.views)
    {
        e.fields(v.camera, v.flags, v.eye, v.at, v.left, v.up, v.fov, v.aspect, v.nearPlane, v.farPlane);
        e.count(v.mask.size());
        for (auto m : v.mask) e.put(m);
    }
    e.count(sample.ui.size());
    for (auto& u : sample.ui) e.fields(u.depth, u.x, u.y, u.width, u.height);
    auto& objects = sample.objects;
    e.count(objects.size());
    std::sort(objects.begin(), objects.end(), [](const auto& a, const auto& b) { return a.key.slot < b.key.slot; });
    for (size_t i=1; i<objects.size(); ++i)
        if (objects[i-1].key.slot == objects[i].key.slot) throw std::logic_error("duplicate object");
    if (jobs == 1 || objects.size() < 2)
    {
        for (const auto& o : objects) e.object(o);
    }
    else
    {
        std::vector<std::future<Bytes>> pieces;
        for (unsigned j = 0; j < jobs; ++j)
            pieces.emplace_back(std::async(std::launch::async, [&, j] {
                Encoder sub;
                for (auto i = objects.size()*j/jobs; i < objects.size()*(j+1)/jobs; ++i)
                    sub.object(objects[i]);
                return std::move(sub.bytes);
            }));
        for (auto& piece : pieces)
        {
            auto bytes = piece.get();
            e.bytes.insert(e.bytes.end(), bytes.begin(), bytes.end());
        }
    }
    return std::move(e.bytes);
}
} // namespace render_extract
