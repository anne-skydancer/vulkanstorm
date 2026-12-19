// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/world_draws.h"
#include "../core/light_work.h"
#include "../core/material_family.h"
#include <cstring>

// Main-view bridge. Identities below are dense, local to this display.
// No image contents, viewer-owned addresses or permission to
// submit the original mutable buffers survive the handoff.
namespace render::live
{
using scene::Index;
using scene::Vec3;
using scene::Vec4;
using scene::none;
using Matrix=std::array<float,16>;
struct Buffer
{
    Index vertices, indices, attributes, indexBytes=2;
    bool rigidMirror{}; // Validated LLFace position and U16 CPU layout.
};
struct Texture
{
    std::uint64_t digest{};
    Index name{}, width{}, height{}, format{}, address{}, filter{}; // diagnostic, never bind by name
    int mip=-1;
    bool mipmaps{}, metadata{};
};
struct Pose
{
    Index actor;
    std::uint64_t skin;
    Index frame;
    world::Range rows; // 12 floats per joint, packed exactly as the viewer sends them
};
struct Material
{
    scene::Family family=scene::Family::legacy;
    std::uint64_t digest{};
    Index flags{}, program=none;
    bool mask{}, fullbright{}, twoSided{};
    float cutoff{}, environment{}, metallic{}, roughness{};
    Vec4 specular{}, base{1,1,1,1};
    Vec3 emissive{};
    // Texture slots: diffuse/media override, base, normal, ORM/specular, emission.
    std::array<Index,5> texture{none,none,none,none,none};
    std::array<std::array<float,5>,4> uv{}; // KHR offset, scale and rotation
    std::array<Index,3> matrices{none,none,none};
    bool operator==(const Material&) const = default;
};
struct Draw
{
    Index pass{}, buffer=none, model=none, actor=none, pose=none;
    Index low{}, high{};
    world::Range range{}, indexedTextures{};
    bool rigged{}, attached{}, control{}, staticWorld{};
    Material material;

    bool staticOpaque() const
    {
        return staticWorld && !rigged && !attached && !control && actor==none &&
               pose==none && model!=none && !material.mask;
    }
};
enum class Path { cluster, pointBox, pointScreen, spotBox, spotScreen };
struct Light
{
    Index object{}, cookie=none;
    Path path{};
    bool attached{};
    Vec3 centre{}, colour{}, params{}, scale{};
    float radius{}, falloff{};
    light_work::Projection projection;
    lamps::Mask faces{};
    bool projector() const { return path==Path::spotBox || path==Path::spotScreen; }
};
struct Packet
{
    world::Range range;
    Index cookie;
};

// Borrowed only while the producer still owns the main-view draw maps.
struct Mirror
{
    std::span<const std::byte> positions;
    std::span<const std::uint16_t> elements;
};

struct Canary
{
    static constexpr Index maxVertices=4096, maxIndices=12288;
    static constexpr Index vertexBudget=32768, indexBudget=98304, drawBudget=64;
    Index draw=none;
    std::vector<Vec4> positions;
    std::vector<Index> indices;

    // The viewer's vertex slot is xyz plus a packed texture index.
    // Keep xyz local, set homogeneous w and rebase all U16 indices.
    bool capture(Index id,const Draw& d,std::span<const std::byte> bytes,
                 std::span<const std::uint16_t> elements)
    {
        static_assert(sizeof(Vec4)==16);
        if (draw!=none || id==none || !d.staticOpaque() || d.high<d.low ||
            d.high-d.low>=maxVertices || !d.range.count || d.range.count%3 ||
            d.range.count>maxIndices || d.high>=bytes.size()/sizeof(Vec4) ||
            std::uint64_t(d.range.first)+d.range.count>elements.size()) return false;
        const auto src=elements.subspan(d.range.first,d.range.count);
        for (auto v:src) if (v<d.low || v>d.high) return false;
        positions.resize(d.high-d.low+1);
        std::memcpy(positions.data(),bytes.data()+sizeof(Vec4)*d.low,positions.size()*sizeof(Vec4));
        for (auto& p:positions)
        {
            p[3]=1;
            if (!scene::finite(p[0]) || !scene::finite(p[1]) || !scene::finite(p[2]))
            {
                positions.clear();
                return false;
            }
        }
        indices.reserve(src.size());
        for (auto v:src) indices.push_back(v-d.low);
        draw=id;
        return true;
    }
};

struct Inputs
{
    std::uint64_t display{};
    Index frame{},width{},height{};
    Matrix view{},projection{};
    std::vector<Buffer> buffers;
    std::vector<Texture> textures;
    std::vector<Matrix> matrices;
    std::vector<Pose> poses;
    std::vector<float> palette;
    std::vector<Index> textureSlots;
    std::vector<Draw> draws;
    std::vector<Light> lights;
    world::Stream solid;
    scene::List pending;
    std::vector<Packet> packets;
    std::vector<Canary> geometry;
    Index staticEligible{}, staticBuffers{}, staticSwitches{};

    // Reject invalid ranges before grouping. In particular a missing
    // palette never silently selects an unskinned program.
    bool ready(const Draw& d) const
    {
        if (d.buffer>=buffers.size() || !d.range.count || d.range.count%3 ||
            d.range.count>INT32_MAX || d.low>d.high) return false;
        const auto& b=buffers[d.buffer];
        if ((b.indexBytes!=2 && b.indexBytes!=4) || d.high>=b.vertices ||
            std::uint64_t(d.range.first)+d.range.count>b.indices ||
            (d.model!=none && d.model>=matrices.size()) ||
            std::uint64_t(d.indexedTextures.first)+d.indexedTextures.count>textureSlots.size()) return false;
        for (auto t:d.material.texture) if (t!=none && t>=textures.size()) return false;
        for (auto m:d.material.matrices) if (m!=none && m>=matrices.size()) return false;
        for (auto t:std::span(textureSlots).subspan(d.indexedTextures.first,d.indexedTextures.count))
            if (t!=none && t>=textures.size()) return false;
        if (d.material.family==scene::Family::material &&
            (d.material.program>=32 || material::decode(d.material.program).ordered() ||
             material::decode(d.material.program).rigged!=d.rigged)) return false;
        if (!d.rigged) return d.pose==none;
        if (d.pose>=poses.size() || d.actor==none) return false;
        const auto& p=poses[d.pose];
        return p.actor==d.actor && p.frame==frame && p.rows.count && p.rows.count%12==0 &&
               std::uint64_t(p.rows.first)+p.rows.count<=palette.size();
    }

    bool sameState(const Draw& a,const Draw& b) const
    {
        return a.pass==b.pass && a.model==b.model && a.pose==b.pose && a.actor==b.actor &&
               a.material==b.material && a.indexedTextures.count==b.indexedTextures.count &&
               std::equal(textureSlots.begin()+a.indexedTextures.first,
                          textureSlots.begin()+a.indexedTextures.first+a.indexedTextures.count,
                          textureSlots.begin()+b.indexedTextures.first);
    }

    // Eligibility concerns the full static list before extraction budgets.
    // Mirror contents (including index values) are read only for the sample.
    bool staticSource(const Draw& d) const
    {
        return d.staticOpaque() && d.buffer<buffers.size() &&
               buffers[d.buffer].indexBytes==2 && buffers[d.buffer].rigidMirror;
    }

    // Prefer one range per source. Then fill from later ranges, restoring
    // draw order before publication. Charge a malformed attempt against
    // the same budgets so bad input cannot cause an unbounded mirror scan.
    void captureGeometry(std::span<const Mirror> mirrors)
    {
        scene::require(geometry.empty() && mirrors.size()==buffers.size());
        std::vector<Index> first(buffers.size(),none);
        Index remaining=Canary::drawBudget, vertices=Canary::vertexBudget, indices=Canary::indexBudget;
        for (unsigned fill=0;fill<2;++fill)
        {
            for (Index i=0;i<draws.size() && remaining && vertices && indices;++i)
            {
                const auto& d=draws[i];
                if (!staticSource(d)) continue;
                auto& representative=first[d.buffer];
                if (fill ? i<=representative : representative!=none) continue;
                if (!ready(d) || d.high-d.low>=Canary::maxVertices ||
                    d.range.count>Canary::maxIndices || d.high-d.low>=vertices ||
                    d.range.count>indices) continue;

                --remaining;
                vertices-=d.high-d.low+1;
                indices-=d.range.count;
                const auto& source=mirrors[d.buffer];
                Canary mesh;
                if (!mesh.capture(i,d,source.positions,source.elements)) continue;
                if (!fill) representative=i;
                geometry.push_back(std::move(mesh));
            }
        }
        std::sort(geometry.begin(),geometry.end(),[](const auto& a,const auto& b){ return a.draw<b.draw; });
    }

    // Consume in render-map order. A state change (including an animated
    // texture matrix or an indexed texture slot) ends the current run.
    // The local handles only identify groups. There is no GL submission.
    void compile()
    {
        scene::require(solid.draws.empty() && pending.empty() && packets.empty());
        const Draw* previous=nullptr;
        std::vector<bool> seen(buffers.size());
        Index lastStatic=none;
        std::uint64_t state=0;
        for (Index i=0;i<draws.size();++i)
        {
            const auto& d=draws[i];
            if (!ready(d))
            {
                pending.push_back(i);
                previous=nullptr;
                continue;
            }
            if (staticSource(d))
            {
                ++staticEligible;
                staticBuffers+=!seen[d.buffer];
                seen[d.buffer]=true;
                // Changes in the filtered sequence, never GL bind counts.
                staticSwitches+=lastStatic!=none && lastStatic!=d.buffer;
                lastStatic=d.buffer;
            }
            if (!previous || !sameState(*previous,d)) ++state;
            const std::uint64_t buffer=1ull+d.buffer;
            const auto texture=d.material.texture[0]==none?d.material.texture[1]:d.material.texture[0];
            solid.add(i,{{display,2*buffer-1},{display,2*buffer},
                         {display,texture==none?0ull:1ull+texture},state});
            previous=&d;
        }
        // Same receiver limit as packetShade: eight entries and one
        // projector slide. Preserve input order even across slide changes.
        for (Index i=0;i<lights.size();++i)
        {
            auto& lamp=lights[i];
            lamp.faces=light_work::layout(lamp.projector(),lamp.projection);
            if (packets.empty() || packets.back().range.count==8 ||
                (lamp.cookie!=none && packets.back().cookie!=none && packets.back().cookie!=lamp.cookie))
                packets.push_back({{i,0},none});
            auto& p=packets.back();
            if (lamp.cookie!=none) p.cookie=lamp.cookie;
            ++p.range.count;
        }
    }
};
}
