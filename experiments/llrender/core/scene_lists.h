// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// CPU admission before view-specific culling, sorting or GPU allocation.
// One immutable publication owns every index used by its readers.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace render::scene
{
using Index = std::uint32_t;
using List = std::vector<Index>;
using Vec3 = std::array<float,3>;
using Vec4 = std::array<float,4>;
using Origin = std::array<double,3>;
constexpr Index none = UINT32_MAX;

struct Key
{
    Index slot=0, generation=0;
    bool operator==(const Key&) const = default;
};
struct Transform
{
    Vec3 position{};
    Vec4 rotation{0,0,0,1};
    Vec3 scale{1,1,1};
    bool operator==(const Transform&) const = default;
};
struct Joint { int index, parent; Transform local; };
enum class Family { unknown, legacy, material, pbr };
enum class Coverage { solid, blend, mask, unresolved };
struct Surface
{
    Index pool, vertices, indices, texture;
    int mip;
    Family family;
    Coverage coverage;
    bool fullbright, twoSided, emissiveAlpha;
    float cutoff, glow;
    Vec4 base;
    Vec3 emissive;
    float metallic, roughness;
    std::array<float,5> uv;
    bool operator==(const Surface&) const = default;
};
struct Lamp
{
    bool projector, eligible, nearby;
    Vec3 color, cone;
    float radius, falloff;
    Index cookie;
};
struct Instance
{
    Key key, skeleton;
    Index type=0;
    int lod=0;
    bool enabled=false, hidden=false, hud=false, attached=false, rigged=false;
    bool avatar=false, control=false, impostor=false, casts=true;
    bool incomplete=false, missingPose=false, unknownBounds=false;
    Vec3 low{}, high{};
    Transform transform;
    std::vector<Surface> surfaces;
    std::vector<Joint> joints;
    std::optional<Lamp> lamp;
};
struct View
{
    Index camera;
    Vec3 eye;
    bool hud, shadow, attachedLights;
    List types; // Explicit ordered set. An empty set admits no draw.
};
struct Overlay { int depth, x, y, width, height; };
struct Input
{
    Index tick=0, width=0, height=0;
    bool world=false;
    Origin origin{};
    std::vector<Instance> objects;
    std::vector<View> views;
    std::vector<Overlay> ui;
};

struct Draw
{
    Index object, face, pose; // pose indexes Frame::poses, or none
    Coverage coverage;
};
struct Candidates
{
    List visible, allAlpha, hudDraws; // draw indices in source order
    List eligibleLights, nearbyLights; // object indices
};
struct Frame
{
    Input scene;
    bool reset=false;
    std::map<Index,Index> bySlot;
    List poses; // object indices, one local joint array per skeleton
    std::vector<Draw> draws;
    // Both caster lists preserve coverage. Blends require transmission
    // handling and masks require the matching texture and cutoff.
    List fixed, moving;
    std::vector<Draw> unresolved; // no implicit opaque or bind-pose substitution
    List eligibleLights, nearbyLights;
    List viewLists;
    std::vector<Candidates> candidates;
    std::vector<Key> removed;

    const Candidates& view(Index i) const { return candidates.at(viewLists.at(i)); }
};

inline void require(bool test)
{
    if (!test) throw std::invalid_argument("invalid scene publication");
}
template<class T> inline bool finite(T x)
{
    using Bits=std::conditional_t<sizeof(T)==4,Index,std::uint64_t>;
    constexpr Bits exponent=std::bit_cast<Bits>(std::numeric_limits<T>::infinity());
    return (std::bit_cast<Bits>(x)&exponent)!=exponent;
}
template<class T,std::size_t N> inline void check(const std::array<T,N>& v)
{
    for (const auto x:v) require(finite(x));
}
inline void check(const Transform& t)
{
    check(t.position); check(t.rotation); check(t.scale);
}
inline Index index(std::size_t n)
{
    if (n>=none) throw std::length_error("scene index overflow");
    return Index(n);
}

// Subtract anchors before adding local offsets. Even a double sum of
// absolute coordinates can lose a small local displacement.
inline Vec3 relative(Origin source, Vec3 local, Origin target, Vec3 eye)
{
    Vec3 result{};
    for (int k=0;k<3;++k)
    {
        const double x=(source[k]-target[k])+(double(local[k])-eye[k]);
        require(finite(x) && std::abs(x)<=std::numeric_limits<float>::max());
        result[k]=float(x);
    }
    return result;
}

class Builder
{
    std::shared_ptr<const Frame> last;
    std::map<Index,Index> generations;

    // Stationary candidate only. No permission to reuse shadow texels
    // without independent geometry, material and texture revisions.
    bool stationary(const Instance& o) const
    {
        if (o.avatar || o.attached || o.rigged || o.unknownBounds || o.skeleton.slot) return false;
        const auto it=last->bySlot.find(o.key.slot);
        if (it==last->bySlot.end()) return false;
        const auto& p=last->scene.objects[it->second];
        return p.key==o.key && p.enabled && !p.hidden && !p.hud && !p.incomplete && p.casts &&
               !p.attached && !p.rigged && !p.avatar && !p.skeleton.slot && !p.unknownBounds &&
               p.type==o.type && p.lod==o.lod && p.low==o.low && p.high==o.high &&
               p.transform==o.transform && p.surfaces==o.surfaces;
    }

    static void admit(Frame& f,Index i,List& poseOf,bool fixed)
    {
        const auto& o=f.scene.objects[i];
        const bool linked=o.skeleton.slot!=0;
        Index owner=i;
        if (linked)
        {
            const auto parent=f.bySlot.find(o.skeleton.slot);
            require(parent!=f.bySlot.end() && !o.avatar);
            owner=parent->second;
            const auto& p=f.scene.objects[owner];
            require(p.key==o.skeleton && p.avatar);
            if (p.hidden || !p.enabled || (p.hud && !o.hud)) return;
        }
        if (!o.enabled || o.hidden) return;
        if (o.lamp && o.lamp->eligible && !o.hud && !o.incomplete)
        {
            f.eligibleLights.push_back(i);
            if (o.lamp->nearby) f.nearbyLights.push_back(i);
        }
        if (o.control) return; // pose source, never a stand-in human
        const auto& root=f.scene.objects[owner];
        const bool posed=o.avatar || o.rigged;
        const bool missing=o.incomplete || o.missingPose ||
            (posed && (!root.avatar || root.joints.empty() || root.missingPose)) ||
            (!posed && std::ranges::find(o.transform.scale,0.f)!=o.transform.scale.end());
        for (Index j=0;j<o.surfaces.size();++j)
        {
            const auto& m=o.surfaces[j];
            if (!m.indices && !m.vertices) continue;
            auto c=m.coverage;
            if (m.family==Family::unknown) c=Coverage::unresolved;
            if (c==Coverage::solid && m.family!=Family::pbr && m.base[3]<1.f) c=Coverage::blend;
            if (c==Coverage::blend && m.base[3]<=0.f) continue;
            if (missing || m.vertices<3 || m.indices<3 || m.indices%3 || c==Coverage::unresolved)
            {
                f.unresolved.push_back({i,j,none,c});
                continue;
            }
            if (posed && poseOf[owner]==none)
            {
                poseOf[owner]=index(f.poses.size());
                f.poses.push_back(owner);
            }
            const Index id=index(f.draws.size());
            f.draws.push_back({i,j,posed ? poseOf[owner] : none,c});
            if (!o.hud && o.casts) (fixed ? f.fixed : f.moving).push_back(id);
        }
    }

    static void prepareViews(Frame& f)
    {
        // Multiple shadow cameras commonly have identical masks. Share
        // admission only. No eye-dependent result is reused across views.
        std::map<std::tuple<bool,bool,bool,List>,Index> masks;
        for (const auto& v:f.scene.views)
        {
            check(v.eye);
            Index previous=0;
            for (auto type:v.types) { require(type>previous); previous=type; }
            require(!v.hud || !v.shadow);
            auto [it,first]=masks.try_emplace({v.hud,v.shadow,v.attachedLights,v.types},
                                               index(f.candidates.size()));
            f.viewLists.push_back(it->second);
            if (!first) continue;
            auto& out=f.candidates.emplace_back();
            const auto allowed=[&](const Instance& o) {
                return std::binary_search(v.types.begin(),v.types.end(),o.type);
            };
            for (Index j=0;j<f.draws.size();++j)
            {
                const auto& d=f.draws[j];
                const auto& o=f.scene.objects[d.object];
                if (o.hud!=v.hud || !allowed(o) || (v.shadow && !o.casts)) continue;
                if (v.hud) out.hudDraws.push_back(j);
                else (d.coverage==Coverage::blend ? out.allAlpha : out.visible).push_back(j);
            }
            if (v.hud || v.shadow) continue;
            for (Index i:f.eligibleLights)
            {
                const auto& o=f.scene.objects[i];
                if (!allowed(o) || (o.attached && !v.attachedLights)) continue;
                out.eligibleLights.push_back(i);
                if (o.lamp->nearby) out.nearbyLights.push_back(i);
            }
        }
    }

public:
    // One writer per input stream. A failed publication cannot retire
    // objects or advance the tick. Readers can retain prior generations.
    std::shared_ptr<const Frame> publish(Input input)
    {
        require(input.tick && input.width && input.height && (!last || input.tick>last->scene.tick));
        require(input.world || (input.objects.empty() && input.views.empty()));
        check(input.origin);
        index(input.objects.size());
        auto next=std::make_shared<Frame>();
        auto& f=*next;
        f.scene=std::move(input);
        const auto& s=f.scene;
        f.reset=!last || s.tick!=last->scene.tick+1 || s.origin!=last->scene.origin ||
                s.world!=last->scene.world;
        auto high=generations;
        for (Index i=0;i<s.objects.size();++i)
        {
            const auto& o=s.objects[i];
            const auto [slot,gen]=o.key;
            require(slot && gen && f.bySlot.emplace(slot,i).second);
            require(gen>high[slot] || (gen==high[slot] && last && last->bySlot.contains(slot)));
            high[slot]=gen;
            require(bool(o.skeleton.slot)==bool(o.skeleton.generation) && (!o.control || o.avatar));
            check(o.transform); check(o.low); check(o.high);
            for (int k=0;k<3;++k) require(o.low[k]<=o.high[k]);
            if (o.lamp)
            {
                const auto& l=*o.lamp;
                check(l.color); check(l.cone);
                require(finite(l.radius) && finite(l.falloff) && (!l.eligible || l.radius>0));
            }
            index(o.surfaces.size());
            for (const auto& m:o.surfaces)
            {
                require(unsigned(m.family)<=unsigned(Family::pbr) &&
                        unsigned(m.coverage)<=unsigned(Coverage::unresolved));
                check(m.base); check(m.emissive); check(m.uv);
                require(finite(m.glow) && finite(m.cutoff) && finite(m.metallic) && finite(m.roughness));
            }
            require(o.joints.empty() || o.avatar);
            // The producer supplies parents before their children. Never
            // publish an ambiguous or cyclic pose. A partial pose stays
            // unresolved and can legitimately have a missing parent.
            std::set<int> seen;
            for (const auto& joint:o.joints)
            {
                check(joint.local);
                require(joint.index>=0 && joint.parent>=-1 &&
                        (joint.parent==-1 || o.missingPose || seen.contains(joint.parent)) &&
                        seen.emplace(joint.index).second);
            }
        }
        if (last)
            for (const auto& p:last->scene.objects)
                if (!f.bySlot.contains(p.key.slot) || high.at(p.key.slot)!=p.key.generation)
                    f.removed.push_back(p.key);
        List poseOf(s.objects.size(),none);
        for (Index i=0;i<s.objects.size();++i)
            admit(f,i,poseOf,!f.reset && stationary(s.objects[i]));
        prepareViews(f);
        generations.swap(high);
        last=std::move(next);
        return last;
    }
};
} // namespace render::scene
