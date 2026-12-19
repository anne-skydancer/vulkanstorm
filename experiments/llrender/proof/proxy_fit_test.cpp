// SPDX-License-Identifier: GPL-3.0-or-later
// Isolate the viewer cache and call the same two U16 meshoptimizer APIs
// as LLMeshOptimizer::simplify without pulling in the viewer or Tracy.
#include <meshoptimizer/meshoptimizer.h>
#define LLPROXY_GEOMETRY_FIXTURE
#include "llproxygeometry.h"
#include <cassert>
#include <cmath>
#include <iostream>

using U32=std::uint32_t;
using U16=std::uint16_t;
using S32=std::int32_t;
using U64=std::uint64_t;
struct LLUUID
{
    int id;
    bool isNull() const { return id==0; }
    bool operator<(const LLUUID& b) const { return id<b.id; }
};
struct LLVolume
{
    LLUUID id;
    const auto& getParams() const { return *this; }
    const LLUUID& getSculptID() const { return id; }
    S32 getSculptLevel() const { return 3; }
};
class alignas(16) LLVector4a
{
public:
    float xyz[4];
    const float* getF32ptr() const { return xyz; }
};
struct LLVolumeFace
{
    S32 mNumVertices,mNumIndices;
    LLVector4a* mPositions;
    U16* mIndices;
};
#define LLMESHOPTIMIZER_H
class LLMeshOptimizer
{
public:
    static U64 simplify(U16* dst,const U16* src,U64 n,const LLVector4a* v,U64 nv,U64 stride,U64 target,
                        float limit,bool spatial,float* error)
    {
        return spatial ? meshopt_simplifySloppy(dst,src,n,v->xyz,nv,stride,target,limit,error) :
                         meshopt_simplify(dst,src,n,v->xyz,nv,stride,target,limit,0,error);
    }
};
#include "llproxyfit.h"

int main()
{
    using namespace llproxy;
    Fitted cache;
    struct { U32 fitted=0,fittedTriangles=0,deferred=0; } stats;
    const LLVolume asset{{1}};
    std::vector<LLVector4a> vertices;
    std::vector<U16> source;
    constexpr int width=101;
    for (int j=0;j<width;j++) for (int i=0;i<width;i++)
    {
        const float u=float(i)/width,v=float(j)/width;
        vertices.push_back({{u,v,std::sin(u*6.f)*std::cos(v*9.f),0.f}});
        if (!i || !j) continue;
        const int d=i+j*width;
        for (int id:{d-width-1,d-width,d-1,d-1,d-width,d}) source.push_back(U16(id));
    }
    LLVolumeFace face{S32(vertices.size()),S32(source.size()),vertices.data(),source.data()};
    Positions out(2);
    Indices indices;
    float height=0;
    int calls=0;
    const auto pose=[&](U16 j,Point& p) {
        const auto& v=vertices.at(j).xyz;
        p={v[0],v[1],v[2]+height};
        ++calls;
        return true;
    };
    cache.begin();
    assert(cache.append(asset,0,face,out,indices,pose,stats));
    const auto selected=indices;
    const auto original=out;
    assert(selected.size()*2<source.size() && *std::min_element(selected.begin(),selected.end())==2);
    assert(*std::max_element(selected.begin(),selected.end())<original.size());
    assert(size_t(calls)==out.size()-2 && size_t(calls)<vertices.size());
    assert(!cache.append(asset,1,face,out,indices,pose,stats) && stats.deferred==1);
    cache.begin();
    out.resize(2); indices.clear(); height=3576.f;
    assert(cache.append(asset,0,face,out,indices,pose,stats));
    assert(selected==indices && out.size()==original.size());
    for (size_t j=2;j<out.size();j++) assert(out[j][2]==original[j][2]+height);
    // Warm reuse leaves admission for one more cold fit.
    assert(cache.append(asset,1,face,out,indices,pose,stats));
    const size_t base=indices.size(),n=out.size();
    assert(!cache.append(asset,0,face,out,indices,[](U16,Point&){return false;},stats));
    assert(indices.size()==base && out.size()==n);
    cache.begin();
    for (int i=0;i<200;++i) cache.append(asset,0,face,out,indices,pose,stats);
    assert((indices.size()-base)/3<=49152 && stats.deferred>1);
    cache.clear();
    cache.begin();
    source[0]=65535;
    assert(!cache.append(asset,0,face,out,indices,pose,stats));
    face.mNumIndices=24;
    assert(!cache.append(asset,3,face,out,indices,pose,stats));
    std::cout<<"Self fit passed, 20000 -> "<<selected.size()/3
             <<" triangles, "<<original.size()-2<<" vertices. Cold cap, reuse, motion, bad input and rollback passed.\n";
}
