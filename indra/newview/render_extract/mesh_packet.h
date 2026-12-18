// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Values owned by the display sample. No borrowed geometry or viewer pointers.
#include "scene.h"
#include <ostream>
#include <set>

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
struct MeshPart
{
    Word face = 0;
    std::vector<Vertex> vertices;
    std::vector<Word> indices;
    std::vector<Matrix> palette;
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

inline bool meshFinite(float x)
{
    return (std::bit_cast<Word>(x)&0x7f800000u) != 0x7f800000u;
}

// Validation and skinning run on the sample writer, never on a GL worker.
// Test every referenced stream before trusting a bound for invalidation.
inline bool validPart(const MeshPart& p, Real3& low, Real3& high)
{
    if (p.vertices.empty() || p.indices.empty() || p.indices.size()%3 || p.palette.empty())
        return false;
    for (auto index:p.indices) if (index>=p.vertices.size()) return false;
    for (auto& m:p.palette)
    {
        for (auto x:m) if (!meshFinite(x)) return false;
        if (m[3]!=0 || m[7]!=0 || m[11]!=0 || m[15]!=1) return false;
    }
    for (auto& v:p.vertices)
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
    Encoder head;
    head.fields(0x4d47314du,textures.empty()?1u:2u,tick);
    head.count(census.size());
    head.put(meshCRC(census));
    head.count(objects.size());
    if (!textures.empty())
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
            payload.put(p.face);
            payload.count(p.vertices.size());
            payload.count(p.indices.size());
            payload.count(p.palette.size());
            for (auto& v:p.vertices) payload.fields(v.position,v.normal,v.uv,v.joints,v.weights);
            for (auto index:p.indices) payload.put(index);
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
