// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llshadowranges.h"

namespace llshadowdemand
{
using llshadowranges::Vec;
using llshadowranges::Box;
using llshadowranges::bounded;

struct Meter
{
    std::uint64_t faces=0, beams=0, rangeBlocks=0, beamBlocks=0, joins=0, duplicateTriangles=0;
};

// An additional filter on a *posed* block, only for a known 512 interior.
// Reuse the guarded face even if the light or its receiver bounds are unknown.
class Face
{
    llshadowranges::Face raster;
    Vec center{}, apex{};
    Vec planes[4]{};
    float reach=0, margin=0, scale=0;
    bool projected=false;
    static float dot(const Vec& a,const Vec& b)
    {
        return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
    }
    static bool unit(const Vec& a)
    {
        return bounded(a[0]) && bounded(a[1]) && bounded(a[2]) && std::abs(dot(a,a)-1.f)<.0001f;
    }
public:
    Meter* meter=nullptr;
    Face(const float* view,const float* projection) : raster(view,projection) {}

    void configure(Vec lamp,Vec origin,float radius,float farDepth,float tangent)
    {
        reach=0;
        projected=false;
        if (!bounded(radius) || !bounded(farDepth) || !bounded(tangent) ||
            radius<=0 || farDepth<radius || farDepth>128 || tangent<=0 || tangent>1.1f) return;
        float offset2=0;
        scale=1+farDepth;
        for (unsigned i=0;i<3;++i)
        {
            if (!bounded(lamp[i]) || !bounded(origin[i])) return;
            const float d=lamp[i]-origin[i];
            offset2+=d*d;
            scale+=std::abs(lamp[i])+std::abs(origin[i]);
        }
        // Every contributing depth is on a segment from the virtual apex
        // to the receiver shifted by at most 25 mm plus the search/PCF
        // and bilinear footprints. Bound both endpoints, including for a
        // projector whose apex is *outside* its physical light sphere.
        const float pitch=2*farDepth*tangent/512.f;
        const float disc=std::min(12*pitch,std::max(.045f,1.4f*pitch));
        margin=.025f+disc+3*pitch;
        center=lamp;
        apex=origin;
        reach=std::max(std::sqrt(offset2),radius+margin);
        if (meter) ++meter->faces;
    }

    // Only the original projector frustum can issue a shadow lookup. Its
    // side-face cube projections cover substantially more than that frustum.
    void beam(Vec forward,Vec right,Vec up,float tx,float ty)
    {
        projected=false;
        if (!reach || !bounded(tx) || !bounded(ty) || tx<=0 || ty<=0 ||
            !unit(forward) || !unit(right) || !unit(up) ||
            std::abs(dot(forward,right))>.0001f || std::abs(dot(forward,up))>.0001f ||
            std::abs(dot(right,up))>.0001f) return;
        for (unsigned k=0;k<4;++k)
        {
            const auto& axis=k<2 ? right : up;
            const float t=k<2 ? tx : ty;
            const float norm=1.f/std::sqrt(t*t+1.f);
            for (unsigned i=0;i<3;++i)
                planes[k][i]=(forward[i]*t+(k%2 ? -axis[i] : axis[i]))*norm;
        }
        projected=true;
        if (meter) ++meter->beams;
    }

    bool outside(const Box& box,const Vec& magnitude) const
    {
        if (raster.outside(box,magnitude)) return true;
        if (!reach) return false;
        // Range::pose has validated the whole block and retained absolute
        // products before cancellation, including at high world Z.
        const float slack=.05f+128.f*std::numeric_limits<float>::epsilon()*
                          (scale+magnitude[0]+magnitude[1]+magnitude[2]);
        float d2=0;
        for (unsigned i=0;i<3;++i)
        {
            const float d=std::max(0.f,std::max(box.lo[i]-center[i],center[i]-box.hi[i]));
            d2+=d*d;
        }
        if (d2>(reach+slack)*(reach+slack))
        {
            if (meter) ++meter->rangeBlocks;
            return true;
        }
        if (projected)
        {
            for (const auto& n:planes)
            {
                float support=0;
                for (unsigned i=0;i<3;++i)
                    support+=n[i]*((n[i]<0 ? box.lo[i] : box.hi[i])-apex[i]);
                if (support < -margin-slack)
                {
                    if (meter) ++meter->beamBlocks;
                    return true;
                }
            }
        }
        return false;
    }
};

// Only within a single opaque depth run sharing buffer, palette, model
// matrix, winding and shader. Keep triangle boundaries and original order.
inline bool join(unsigned first,unsigned& count,unsigned next,unsigned size,Meter& meter)
{
    if (!count || !size || count%3 || size%3 || next<first || next-first>count ||
        (next-first)%3 || size>std::numeric_limits<unsigned>::max()-next) return false;
    const unsigned overlap=std::min(size,count-(next-first));
    count+=size-overlap;
    ++meter.joins;
    meter.duplicateTriangles+=overlap/3;
    return true;
}
}
