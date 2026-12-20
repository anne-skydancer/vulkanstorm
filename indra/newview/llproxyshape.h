// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <vector>

namespace llproxy
{
using Point = std::array<float,3>;
using Index = std::uint32_t;
using Positions = std::vector<Point>;
using Indices = std::vector<Index>;

inline bool bounded(float x)
{
    return (std::bit_cast<std::uint32_t>(x)&0x7fffffffu)<=0x49800000u;
}

// Each patch selects bind-pose representatives for the eight corners
// and six sides of a closed shell. Only these point numbers persist.
// The template indices below never come from the creator's triangle list.
struct Selection
{
    static constexpr Index points=14, triangles=24, maxPatches=4;
    std::array<std::uint16_t,points*maxPatches> ids{};
    Index patches=0;
    struct Sample { Point p; std::uint16_t id; };

    void fit(Sample* first,Sample* last,Index depth)
    {
        Point lo=first->p, hi=lo, center, half;
        for (auto* it=first+1;it!=last;++it)
            for (int k=0;k<3;++k)
            {
                lo[k]=std::min(lo[k],it->p[k]);
                hi[k]=std::max(hi[k],it->p[k]);
            }
        for (int k=0;k<3;++k)
        {
            center[k]=.5f*(lo[k]+hi[k]);
            half[k]=.5f*(hi[k]-lo[k]);
        }
        // Split long or disconnected pieces before taking a convex span.
        // Fixed midplanes make the partition independent of the animation.
        const auto axis=std::max_element(half.begin(),half.end())-half.begin();
        if (depth && last-first>=32 && half[axis]>1.e-6f)
        {
            auto* mid=std::partition(first,last,[&](const Sample& s){return s.p[axis]<center[axis];});
            if (mid-first>=8 && last-mid>=8)
            {
                fit(first,mid,depth-1);
                fit(mid,last,depth-1);
                return;
            }
        }
        auto* dst=ids.data()+points*patches++;
        std::array<float,points> best;
        best.fill(-1.e9f);
        for (auto* it=first;it!=last;++it)
        {
            Point q;
            for (int k=0;k<3;++k) q[k]=(it->p[k]-center[k])/std::max(half[k],1.e-6f);
            const auto consider=[&](Index j,float score) {
                if (score>best[j]) { best[j]=score; dst[j]=it->id; }
            };
            const float norm=q[0]*q[0]+q[1]*q[1]+q[2]*q[2];
            for (Index j=0;j<8;++j)
                consider(j,(j&1?q[0]:-q[0])+(j&2?q[1]:-q[1])+(j&4?q[2]:-q[2]));
            for (Index k=0;k<3;++k)
            {
                consider(8+2*k,-q[k]-.2f*norm);
                consider(9+2*k, q[k]-.2f*norm);
            }
        }
    }

    template<class Read>
    bool build(Index indexCount, Index vertexCount, Read read)
    {
        patches=0;
        if (!indexCount || indexCount%3 || !vertexCount || vertexCount>65536) return false;
        // A bounded stratified sample of referenced vertices only. Avoid
        // a fixed stride that repeatedly hits the same triangle corner.
        Sample samples[192];
        const Index n=std::min(indexCount,192u);
        for (Index j=0;j<n;++j)
        {
            const auto start=Index(std::uint64_t(j)*indexCount/n);
            const auto end=Index(std::uint64_t(j+1)*indexCount/n);
            auto& s=samples[j];
            if (!read(start+(j*2654435761u)%(end-start),s.id,s.p) || s.id>=vertexCount ||
                !bounded(s.p[0]) || !bounded(s.p[1]) || !bounded(s.p[2])) return false;
        }
        fit(samples,samples+n,indexCount>=1536 ? 2 : indexCount>=192 ? 1 : 0);
        return patches!=0;
    }

    static void shell(Indices& out,Index first)
    {
        for (Index axis=0;axis<3;++axis)
        {
            const Index u=1u<<((axis+1)%3), v=1u<<((axis+2)%3);
            for (Index side=0;side<2;++side)
            {
                const Index a=side<<axis;
                const Index ring[]={a,a+(side?u:v),a+u+v,a+(side?v:u),a};
                for (Index j=0;j<4;++j)
                {
                    out.push_back(first+8+2*axis+side);
                    out.push_back(first+ring[j]);
                    out.push_back(first+ring[j+1]);
                }
            }
        }
    }

    template<class Pose>
    bool emit(Positions& positions,Indices& indices,Pose pose) const
    {
        const Index first=Index(positions.size());
        if (!patches || patches>maxPatches) return false;
        for (Index j=0;j<points*patches;++j)
        {
            Point p;
            if (!pose(ids[j],p) || !bounded(p[0]) || !bounded(p[1]) || !bounded(p[2]))
            {
                positions.resize(first);
                return false;
            }
            positions.push_back(p);
        }
        for (Index j=0;j<patches;++j) shell(indices,first+j*points);
        return true;
    }
};

// Normalize translation as well as rotation. At high region elevations
// even a small error in the original weight sum is otherwise significant.
template<class Influence,class Transform>
bool skin(const float* p,const Influence& vertex,Transform transform,Point& result)
{
    double sum=0;
    std::array<double,3> xyz{};
    for (int j=0;j<4;++j)
    {
        const double w=vertex.weights[j];
        if (!w) continue;
        const auto* m=transform(vertex.joints[j]);
        if (!m || w<0) return false;
        sum+=w;
        for (int k=0;k<3;++k)
            xyz[k]+=w*(double(m[k])*p[0]+double(m[k+4])*p[1]+double(m[k+8])*p[2]+m[k+12]);
    }
    if (!(sum>0)) return false;
    for (int k=0;k<3;++k) result[k]=float(xyz[k]/sum);
    return true;
}

}
