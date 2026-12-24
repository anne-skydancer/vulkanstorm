// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Values owned by the display sample. No borrowed geometry or viewer pointers.
#include "scene.h"
#include <cstring>
#include <memory>
#include <ostream>
#include <set>
#include <tuple>

namespace render_extract
{
using Matrix = std::array<float,16>;
using Swatches = std::map<Word,Bytes>;
constexpr Word swatchSide = 64;
constexpr Word swatchLimit = 1024;
constexpr Word swatchBytes = swatchSide*swatchSide*4;
struct Vertex
{
    Real3 position{}, normal{};
    std::array<float,2> uv{};
    std::array<Word,4> joints{};
    Real4 weights{1,0,0,0};
};
struct MeshStream
{
    std::vector<Vertex> vertices;
    std::vector<Word> indices;
};
struct MeshPart : MeshStream
{
    Word face = 0;
    std::vector<Matrix> palette;
    std::shared_ptr<const MeshStream> shared;
    const MeshStream& stream() const { return shared ? *shared : static_cast<const MeshStream&>(*this); }
};
enum MeshIssue : Word
{
    MeshMissing=1, MeshInvalid=2, MeshNoPose=4, MeshLimit=8, MeshCoverage=16, MeshUnsupported=32
};
enum MeshKind : Word { VolumeGeometry=1, BodyGeometry=2, ControlGeometry=3 };
struct MeshObject
{
    Key key, parent;
    Word kind=VolumeGeometry, issues=0;
    Real3 low{}, high{};
    std::vector<Key> expected;
    std::vector<MeshPart> parts;
};
struct MeshBudget
{
    size_t remaining = 384u<<20;
    bool take(size_t vertices, size_t indices, size_t matrices)
    {
        if (vertices>1048576 || indices>6291456 || matrices>4096) return false;
        size_t bytes = 16+64*vertices+4*indices+64*matrices;
        if (bytes>remaining) return false;
        remaining -= bytes;
        return true;
    }
};

// One dictionary per admitted sample. A short signature only narrows the
// search. Require identical bytes before sharing any geometry. Every draw
// still pays for its own palette, including rigid and controller members.
class MeshStreams
{
    using Signature = std::tuple<size_t,size_t,Word,Word,Word,Word>;
    using Ref = std::shared_ptr<const MeshStream>;
    std::multimap<Signature,Ref> known;
    std::map<std::tuple<const void*,bool,size_t>,Ref> sources;
    size_t expanded = 0;
public:
    template<typename Copy>
    Word admit(MeshBudget& budget, MeshPart& part, const void* face, bool rigged,
               size_t n, size_t ni, Copy copy)
    {
        static_assert(sizeof(Vertex)==64 && sizeof(Word)==4);
        const auto nm = part.palette.size();
        if (!n || !ni || n>1048576 || ni>6291456 || !nm || nm>4096) return MeshInvalid;
        const size_t bytes=n*64+ni*4;
        // Bound repeated work independently of the size of the dictionary.
        if (expanded+bytes>(1536ull<<20) || budget.remaining<20+64*nm) return MeshLimit;
        auto source=std::make_tuple(face,rigged,nm);
        auto prior=sources.find(source);
        if (prior!=sources.end())
            part.shared=prior->second;
        else
        {
            if (!copy() || part.vertices.size()!=n || part.indices.size()!=ni) return MeshInvalid;
            const auto& v=part.vertices;
            Signature sig{n,ni,std::bit_cast<Word>(v[0].position[0]),
                          std::bit_cast<Word>(v[n/2].position[1]),
                          std::bit_cast<Word>(v.back().position[2]),part.indices[ni/2]};
            auto [begin,end]=known.equal_range(sig);
            for (auto it=begin;it!=end;++it)
            {
                const auto& other=*it->second;
                if (!std::memcmp(v.data(),other.vertices.data(),n*64) &&
                    !std::memcmp(part.indices.data(),other.indices.data(),ni*4))
                {
                    part.shared=it->second;
                    static_cast<MeshStream&>(part)=MeshStream{};
                    break;
                }
            }
            if (!part.shared)
            {
                if (bytes+20+64*nm>budget.remaining) return MeshLimit;
                part.shared=std::make_shared<MeshStream>(std::move(static_cast<MeshStream&>(part)));
                known.emplace(sig,part.shared);
                budget.remaining-=bytes;
            }
            sources.emplace(source,part.shared);
        }
        budget.remaining-=20+64*nm;
        expanded+=bytes;
        return 0;
    }
};

inline bool meshFinite(float x)
{
    return (std::bit_cast<Word>(x)&0x7f800000u) != 0x7f800000u;
}

// Validation and skinning run on the sample writer, never on a GL worker.
// Test every referenced stream before trusting a bound for invalidation.
inline bool validPart(const MeshPart& p, Real3& low, Real3& high)
{
    const auto& data=p.stream();
    if (data.vertices.empty() || data.indices.empty() || data.indices.size()%3 || p.palette.empty())
        return false;
    for (auto index:data.indices) if (index>=data.vertices.size()) return false;
    for (auto& m:p.palette)
    {
        for (auto x:m) if (!meshFinite(x)) return false;
        if (m[3]!=0 || m[7]!=0 || m[11]!=0 || m[15]!=1) return false;
    }
    for (auto& v:data.vertices)
    {
        for (auto x:v.position) if (!meshFinite(x)) return false;
        for (auto x:v.normal) if (!meshFinite(x)) return false;
        for (auto x:v.uv) if (!meshFinite(x)) return false;
        std::array<double,3> xyz{};
        double sum=0;
        for (int j=0; j<4; ++j)
        {
            const double w=v.weights[j];
            if (v.joints[j]>=p.palette.size() || !meshFinite(v.weights[j]) || w<0) return false;
            if (w==0) continue;
            const auto& m=p.palette[v.joints[j]];
            sum+=w;
            for (int a=0; a<3; ++a)
                xyz[a]+=w*(double(m[a])*v.position[0]+double(m[a+4])*v.position[1]+
                           double(m[a+8])*v.position[2]+m[a+12]);
        }
        if (std::abs(sum-1)>1.e-5) return false;
        for (int a=0; a<3; ++a)
        {
            float x=static_cast<float>(xyz[a]/sum);
            if (!meshFinite(x) || std::abs(x)>1.e8f) return false;
            low[a]=std::min(low[a],x);
            high[a]=std::max(high[a],x);
        }
    }
    return true;
}

inline void completeMeshes(std::vector<MeshObject>& objects)
{
    std::sort(objects.begin(),objects.end(),[](auto& a,auto& b){return a.key.slot<b.key.slot;});
    std::map<Word,MeshObject*> bySlot;
    std::map<Word,std::set<Word>> linked;
    for (auto& m:objects)
    {
        if (!m.key.slot || !m.key.generation || !bySlot.emplace(m.key.slot,&m).second)
            throw std::logic_error("duplicate geometry identity");
        if (m.parent.slot) linked[m.parent.slot].insert(m.key.slot);
        m.low.fill(std::numeric_limits<float>::max());
        m.high.fill(std::numeric_limits<float>::lowest());
        if (m.kind==ControlGeometry) continue;
        std::set<Word> faces;
        std::erase_if(m.parts,[&](const MeshPart& p) {
            Real3 lo=m.low, hi=m.high;
            if (!faces.insert(p.face).second || !validPart(p,lo,hi))
            {
                m.issues |= MeshInvalid;
                return true;
            }
            m.low=lo;
            m.high=hi;
            return false;
        });
        if (m.parts.empty())
        {
            m.issues |= MeshMissing;
            m.low=m.high=Real3{};
        }
        else for (int a=0;a<3;++a)
        {
            m.low[a]=std::nextafter(m.low[a],std::numeric_limits<float>::lowest());
            m.high[a]=std::nextafter(m.high[a],std::numeric_limits<float>::max());
        }
    }
    for (auto& owner:objects)
    {
        if (owner.kind!=ControlGeometry) continue;
        std::set<Word> expected;
        for (auto key:owner.expected)
        {
            auto it=bySlot.find(key.slot);
            if (!expected.insert(key.slot).second || it==bySlot.end() || it->second->key!=key ||
                it->second->parent!=owner.key || it->second->kind!=VolumeGeometry || it->second->issues)
            {
                owner.issues |= MeshCoverage;
                continue;
            }
            for (int a=0;a<3;++a)
            {
                owner.low[a]=std::min(owner.low[a],it->second->low[a]);
                owner.high[a]=std::max(owner.high[a],it->second->high[a]);
            }
        }
        if (expected.empty() || linked[owner.key.slot]!=expected) owner.issues |= MeshCoverage;
        if (owner.issues) owner.low=owner.high=Real3{};
    }
}

// CRC protects against accidental mixing of sessions and corrupt payloads.
// Each object has a separate length and checksum so the writer need only
// stage one object in addition to the immutable census.
inline Word meshCRC(const Bytes& data)
{
    static constexpr auto table=[] {
        std::array<Word,256> entries{};
        for (Word i=0;i<256;++i)
        {
            Word x=i;
            for (int j=0;j<8;++j) x=(x>>1)^((x&1u)?0xedb88320u:0u);
            entries[i]=x;
        }
        return entries;
    }();
    Word hash=0xffffffffu;
    for (auto b:data) hash=table[(hash^b)&255u]^(hash>>8);
    return ~hash;
}

inline void writeMeshes(std::ostream& out, Word tick, const Bytes& census,
                        std::vector<MeshObject> objects, const Swatches& textures={})
{
    completeMeshes(objects);
    auto write=[&](const Bytes& bytes){
        out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
        if (!out) throw std::runtime_error("mesh output failed");
    };
    // v3 stream indices follow first use in sorted output order. Address
    // identity never crosses the wire. Body streams may still be inline.
    bool dictionary=false;
    for (const auto& m:objects)
        for (const auto& p:m.parts)
            if (p.shared) dictionary=true;
    std::map<const MeshStream*,Word> ids;
    Encoder head;
    head.fields(0x4d47314du,dictionary?3u:(textures.empty()?1u:2u),tick);
    head.count(census.size());
    head.put(meshCRC(census));
    head.count(objects.size());
    if (dictionary || !textures.empty())
    {
        if (textures.size()>swatchLimit) throw std::length_error("base texture budget");
        head.count(textures.size());
    }
    write(head.bytes);
    for (auto& [token,rgba]:textures)
    {
        if (!token || rgba.size()!=swatchBytes) throw std::logic_error("invalid base texture");
        head.bytes.clear();
        head.put(token);
        head.bytes.insert(head.bytes.end(),rgba.begin(),rgba.end());
        head.put(meshCRC(head.bytes));
        write(head.bytes);
    }
    Encoder payload;
    for (auto& m:objects)
    {
        payload.bytes.clear();
        payload.fields(m.key,m.parent,m.kind,m.issues,m.low,m.high);
        payload.count(m.expected.size());
        for (auto k:m.expected) payload.put(k);
        payload.count(m.parts.size());
        for (auto& p:m.parts)
        {
            const auto& data=p.stream();
            payload.put(p.face);
            payload.count(data.vertices.size());
            payload.count(data.indices.size());
            payload.count(p.palette.size());
            bool define=true;
            if (dictionary)
            {
                auto [it,first]=ids.try_emplace(&data,static_cast<Word>(ids.size())+1u);
                payload.put(it->second);
                define=first;
            }
            if (define)
            {
                for (auto& v:data.vertices) payload.fields(v.position,v.normal,v.uv,v.joints,v.weights);
                for (auto index:data.indices) payload.put(index);
            }
            for (auto& matrix:p.palette) payload.put(matrix);
        }
        head.bytes.clear();
        head.count(payload.bytes.size());
        head.put(meshCRC(payload.bytes));
        write(head.bytes);
        write(payload.bytes);
    }
}
} // namespace render_extract
