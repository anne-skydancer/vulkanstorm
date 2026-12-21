// SPDX-License-Identifier: GPL-3.0-or-later
// Isolate the viewer cache and call the same two U16 meshoptimizer APIs
// as LLMeshOptimizer::simplify without pulling in the viewer or Tracy.
#include <meshoptimizer/meshoptimizer.h>
#include "../../indra/newview/llproxyshape.h"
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
    float detail=4.f;
    U32 type=5;
    const auto& getParams() const { return *this; }
    const LLUUID& getSculptID() const { return id; }
    float getDetail() const { return detail; }
    U32 getSculptType() const { return type; }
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

// Reproduce a seamed waist's measured counts without the creator's mesh.
// The two fits select disjoint source vertices. Even a failed retry writes
// to its destination, so accidentally overwriting the first fit is visible.
struct WaistFit
{
    static constexpr U32 input=86103,topology=27992,limit=12288;
    U32 triangles=topology,retryIndices=limit*3,firstCalls=0,retryCalls=0;
    bool invalidIndex=false;
    U64 simplify(U16* dst,U64 target,bool spatial)
    {
        assert(target==(spatial ? limit*3 : (input/16)*3));
        if (spatial) ++retryCalls;
        else ++firstCalls;
        const U32 count=spatial ? retryIndices : triangles*3;
        for (U32 i=0;i<std::max(3u,count);++i) dst[i]=U16((spatial ? 3 : 0)+i%3);
        if (spatial && invalidIndex) dst[count-1]=7;
        return count;
    }
};

#define LLMESHOPTIMIZER_H
class LLMeshOptimizer
{
public:
    static inline WaistFit waist;
    static U64 simplify(U16* dst,const U16* src,U64 n,const LLVector4a* v,U64 nv,U64 stride,U64 target,
                        float limit,bool spatial,float* error)
    {
        if (n==3*WaistFit::input && nv==7) return waist.simplify(dst,target,spatial);
        return spatial ? meshopt_simplifySloppy(dst,src,n,v->xyz,nv,stride,target,limit,error) :
                         meshopt_simplify(dst,src,n,v->xyz,nv,stride,target,limit,0,error);
    }
};
#include "../../indra/newview/llproxyfit.h"

static void checkWaistFit()
{
    using namespace llproxy;
    constexpr U32 limit=WaistFit::limit;
    const LLVolume mesh{{2}};
    LLVector4a vertices[7]={{{0,0,0,0}},{{1,0,0,0}},{{0,1,0,0}},
                            {{3,0,0,0}},{{4,0,0,0}},{{3,1,0,0}},{{0,0,1,0}}};
    std::vector<U16> source(3*WaistFit::input);
    for (size_t i=0;i<source.size();++i) source[i]=U16(i%6);
    source.back()=6;
    LLVolumeFace face{7,S32(source.size()),vertices,source.data()};
    std::array<float,16> hip{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1},spine=hip;
    const auto pose=[&](U32 j) { return j==0 ? hip.data() : spine.data(); };
    const auto read=[&](U16 j,Fitted::Bind& dst) {
        assert(j<7);
        std::copy_n(vertices[j].xyz,3,dst.position.begin());
        dst.joints={0,1,0,0};
        dst.weights={.25f,.75f,0,0};
        return true;
    };
    const auto check=[&](U32 topology,U32 retryIndices,bool invalidIndex,bool useRetry,bool loaded=false) {
        Fitted cache;
        Positions out;
        Indices indices;
        const auto append=[&](int slot) {
            return cache.append(mesh,slot,face,true,2,out,indices,read,pose);
        };
        auto& mock=LLMeshOptimizer::waist;
        if (loaded)
        {
            // Warm one other fit on its own display. Three copies consume
            // the 36,516 triangles already submitted before the waist.
            cache.begin();
            mock={12172};
            assert(append(0) && !mock.retryCalls);
        }
        mock={topology,retryIndices,0,0,invalidIndex};
        for (int frame=0;frame<2;++frame)
        {
            cache.begin();
            out.clear();
            indices.clear();
            spine[12]=float(frame)*4.f;
            if (loaded)
            {
                for (int copy=0;copy<3;++copy) assert(append(0));
                assert(indices.size()==36516*3);
            }
            const auto first=out.size(),base=indices.size();
            assert(append(1));
            assert(mock.firstCalls==1 && mock.retryCalls==U32(topology>limit));
            assert(indices.size()-base==(useRetry ? retryIndices : 3*topology));
            assert(indices.size()<=49152*3 && out.size()==first+3);
            assert(out[first][0]==(useRetry ? 3.f : 0.f)+.75f*spine[12]);
            for (size_t i=base;i<indices.size();++i) assert(indices[i]==first+(i-base)%3);
        }
    };
    check(WaistFit::topology,limit*3,false,true,true);
    check(limit,limit*3,false,false);
    check(limit+1,8000*3,false,true);
    check(WaistFit::topology,0,false,false);
    check(WaistFit::topology,3,false,false);
    check(WaistFit::topology,limit*3-1,false,false);
    check(WaistFit::topology,limit*3,true,false);
    check(WaistFit::topology,(limit+1)*3,false,false);
}

void checkWornUVs()
{
    using namespace llproxy;
    constexpr float quarterTurn=1.570796327f;
    WornSurface s{17,.5f};
    s.legacy(2.f,3.f,quarterTurn,.25f,-.5f);
    auto p=s.transform({.25f,.75f});
    assert(std::abs(p[0]-1.25f)<1e-6f && std::abs(p[1]-.75f)<1e-6f);
    // Apply KHR scale, clockwise rotation and offset between the V flips
    // of textureUtilV after the animated UV (1.25, .75).
    s.khr(2.f,3.f,quarterTurn,.25f,-.5f);
    p=s.transform({.25f,.75f});
    assert(std::abs(p[0]-1.f)<1e-6f && std::abs(p[1]-4.f)<1e-6f);

    WornStream stream;
    const auto uv=[](size_t) { return UV{.25f,.75f}; };
    stream.append(3,3,3,s,uv);
    const auto saved=stream.vertices;
    ++s.texture;
    stream.append(6,3,6,s,[](size_t i) {
        return UV{0.f,i==2 ? std::numeric_limits<float>::quiet_NaN() : 1.f};
    });
    assert(stream.vertices==saved && stream.batches.front().used==1);
    --s.texture;
    stream.append(9,3,9,s,uv);
    assert(stream.batches.size()==1 && stream.batches[0].used==1);
    for (size_t i=0;i<12;++i)
        assert(stream.vertices[i][3]==float((i/3)%2));
    stream.begin();
    assert(stream.vertices.empty() && stream.batches.empty());
}

int main()
{
    using namespace llproxy;
    checkWornUVs();
    checkWaistFit();
    Fitted cache;
    const LLVolume asset{{1}},lower{{1},1.f};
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
    using Matrix=std::array<float,16>;
    Matrix left{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    Matrix right=left;
    const auto pose=[&](U32 j) -> const float* {
        return j==0 ? left.data() : j==1 ? right.data() : nullptr;
    };
    int calls=0;
    const auto read=[&](U16 j,Fitted::Bind& dst) {
        const auto& v=vertices.at(j).xyz;
        dst.position={v[0],v[1],v[2]};
        dst.uv={float(j)/65536.f,.25f};
        dst.joints={0,1,0,0};
        dst.weights={.25f,.75f,0,0};
        ++calls;
        return true;
    };
    const auto next=[&] { cache.begin(); out.resize(2); indices.clear(); };
    const auto append=[&](int slot) {
        return cache.append(asset,slot,face,true,2,out,indices,read,pose);
    };
    next();
    assert(append(0));
    const auto selected=indices;
    const auto original=out;
    assert(selected.size()*2<source.size() && *std::min_element(selected.begin(),selected.end())==2);
    assert(*std::max_element(selected.begin(),selected.end())<original.size());
    assert(size_t(calls)==out.size()-2 && size_t(calls)<vertices.size());
    assert(!append(1));
    next();
    left[14]=right[14]=3576.f;
    assert(append(0));
    assert(selected==indices && out.size()==original.size());
    for (size_t j=2;j<out.size();j++) assert(out[j][2]==original[j][2]+left[14]);
    // Warm reuse leaves admission for one more cold fit.
    assert(append(1));
    const size_t base=indices.size(),n=out.size();
    const auto unavailable=[](U16,Fitted::Bind&) { return false; };
    // A lower LOD has no matching indices. Keep the source UV from the
    // successful fit and apply the current material, including animation.
    WornStream worn;
    WornSurface surface{17,.5f};
    surface.legacy(1.f,1.f,0.f,.25f,.125f);
    assert(!cache.append(asset,0,face,true,2,out,indices,unavailable,pose));
    assert(indices.size()==base && out.size()==n);
    cache.begin();
    for (int i=0;i<200;++i) append(0);
    assert((indices.size()-base)/3<=49152);

    // Alternate original, tiny and omitted LODs. A visible triangle
    // cannot be reduced, and the explicit NoGeometry slot has no weights.
    LLVector4a tiny[3]{};
    U16 small[]={0,1,2},none[]={0,0,0};
    const LLVolumeFace low{3,3,tiny,small},omitted{1,3,tiny,none};
    const auto cross=[&](const LLVolume& mesh,const LLVolumeFace& f,bool stable,U32 slots) {
        worn.begin();
        return cache.append(mesh,0,f,stable,slots,out,indices,unavailable,pose,&worn,surface);
    };
    for (int i=0;i<120;++i)
    {
        next();
        left[12]=float(i);
        right[12]=-float(i);
        const int before=calls;
        if (i%2)
        {
            assert(cross(lower,i%4==1 ? low : omitted,true,2));
            assert(worn.batches.size()==1 && worn.batches[0].textures[0]==17);
            assert(worn.vertices.size()==out.size() && worn.vertices[1][3]==0.f);
            for (size_t j=2;j<out.size();++j)
                assert(worn.vertices[j][0]>=.25f && worn.vertices[j][1]==.375f &&
                       worn.vertices[j][2]==.5f && worn.vertices[j][3]==1.f);
            assert(before==calls);
        }
        else assert(append(0));
        assert(indices==selected && out.size()==original.size());
        for (size_t j=2;j<out.size();++j)
        {
            assert(out[j][0]==original[j][0]-.5f*float(i));
            assert(out[j][1]==original[j][1]);
            assert(out[j][2]==original[j][2]+left[14]);
        }
    }

    // Bind coordinates and weights can change on the original LOD.
    // Cross-LOD sampling must use the refreshed selection with the current
    // joint mapping. A missing joint may never replay a previous position.
    next();
    const auto morph=[&](U16 j,Fitted::Bind& v) {
        read(j,v);
        v.position[1]+=2.f;
        v.weights={0,1,0,0};
        return true;
    };
    assert(cache.append(asset,0,face,true,2,out,indices,morph,pose));
    next();
    right[13]=-3.f;
    assert(cross(lower,omitted,true,2));
    for (size_t j=2;j<out.size();++j)
        assert(out[j][1]==(original[j][1]+2.f)-3.f);
    next();
    const auto missing=[](U32) -> const float* { return nullptr; };
    assert(!cache.append(lower,0,low,true,2,out,indices,unavailable,missing));
    assert(!cross({{2},1.f},low,true,2));        // replaced asset
    assert(!cross({{1},1.f,133},low,true,2));    // mirror flag
    assert(!cross(lower,low,true,0));           // changed to rigid
    assert(!cross(lower,low,true,1));           // changed skin slot layout
    assert(!cross(lower,low,false,2));           // editable local mesh
    assert(!cache.append(lower,1,low,true,2,out,indices,unavailable,pose));
    assert(indices.empty() && out.size()==2);

    // Alpha zero or detach omits the call completely. On return a
    // vanished source LOD cannot revive an expired entry.
    next();
    assert(indices.empty() && out.size()==2);
    next();
    assert(!cross(lower,low,true,2));
    assert(append(0));
    next();
    int partial=0;
    const auto interrupted=[&](U16 j,Fitted::Bind& v) {
        return ++partial<10 && read(j,v);
    };
    assert(!cache.append(asset,0,face,true,2,out,indices,interrupted,pose));
    assert(out.size()==2 && indices.empty());
    next();
    assert(!cross(lower,low,true,2));

    // Mutable mesh control always reads the selected LOD.
    assert(cache.append(asset,0,face,false,2,out,indices,read,pose));
    next();
    assert(!cross(lower,low,false,2));

    // Login at a distance. Start with a low-detail grid, then defer
    // promotion for one display while another cold face has the budget.
    const LLVolumeFace coarse{6*width,5*(width-1)*6,vertices.data(),source.data()};
    next();
    assert(cache.append(lower,0,coarse,true,2,out,indices,read,pose));
    const size_t coarseN=indices.size();
    assert(coarseN>0 && coarseN<selected.size());
    next();
    assert(append(9));
    assert(append(0));
    assert(indices.size()==selected.size()+coarseN);
    next();
    assert(append(0) && indices==selected);
    next();
    assert(cross(lower,coarse,true,2) && indices==selected);

    // An identical attachment copy in another allocation shares the
    // reduction but cannot inherit the first copy's transform.
    auto otherVertices=vertices;
    auto otherSource=source;
    const LLVolumeFace copy{face.mNumVertices,face.mNumIndices,otherVertices.data(),otherSource.data()};
    const size_t start=out.size();
    const auto offset=right[13];
    right[13]+=4.f;
    assert(cache.append(asset,0,copy,true,2,out,indices,read,pose));
    assert(indices.size()==2*selected.size());
    for (size_t j=2;j<start;++j)
        assert(out[start+j-2][1]==original[j][1]+.75f*(offset+4.f));
    assert(append(1)); // no extra cold reduction for the copy

    // Rigid attachments use the current object matrix after a downgrade.
    next();
    const auto rigid=[&](U16 j,Fitted::Bind& dst) {
        std::copy_n(vertices[j].xyz,3,dst.position.begin());
        return true;
    };
    assert(cache.append(asset,0,face,true,0,out,indices,rigid,pose));
    next();
    left[12]=29.f;
    assert(cross(lower,low,true,0) && indices==selected);
    for (size_t j=2;j<out.size();++j) assert(out[j][0]==original[j][0]+29.f);

    // Malformed higher-detail input cannot impersonate a budget delay.
    next();
    assert(cache.append(lower,0,coarse,true,2,out,indices,read,pose));
    next();
    otherSource[0]=65535;
    assert(!cache.append(asset,0,copy,true,2,out,indices,read,pose));
    assert(indices.empty() && out.size()==2);

    // Exhaust the entry limit with cheap irreducible faces. Revisiting
    // already attempted slots must leave room for subsequent cold work.
    cache.clear();
    U16 repeated[27];
    for (U16 i=0;i<27;++i) repeated[i]=U16(i%3);
    LLVolumeFace irreducible{3,27,tiny,repeated};
    int slot=0;
    for (int pass=0;pass<4;++pass)
    {
        next();
        const int end=std::min(slot+2500,8192);
        for (int i=0;i<end;++i)
            assert(!cache.append(asset,i,irreducible,true,2,out,indices,unavailable,pose));
        slot=end;
    }
    assert(!cache.append(asset,slot,irreducible,true,2,out,indices,unavailable,pose));
    next();
    next();
    assert(append(0));
    cache.clear();
    cache.begin();
    source[0]=65535;
    assert(!append(0));
    face.mNumIndices=24;
    assert(!append(3));
    std::cout<<"Self fit passed, 20000 -> "<<selected.size()/3
             <<" triangles, "<<original.size()-2<<" vertices. 120 LOD swaps, motion, "
               "refresh, invalidation, limits and rollback passed.\n";
}
