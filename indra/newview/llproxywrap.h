// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// One closed skin around a whole dressed person, for the shadows under lamps.
//
// Worn pieces that are simplified one by one leave gaps: open edges shrink
// away from each other and loose pieces fall apart. So the body and everything
// worn on it is wrapped together, once, in the rest pose:
//   1. a grid over the person: the cells that any surface touches,
//   2. the boundary of those cells, with what the outside cannot reach filled,
//   3. every corner moved onto the nearest point of a surface; the two sides
//      of a cloth fall together there and are kept once,
//   4. simplified while the surface moves by no more than `error`, and further
//      only when more than `most` triangles are left.
// A point keeps the bones of the surface it lies on, so the skin moves with the
// person. Study and measurements: 28 December 2026, 817 worn meshes, 60 outfits.
//
// Nothing here knows the viewer: it runs on a worker and in a test of its own.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace llproxy::wrap
{
using Point = std::array<float,3>;

// A point that follows up to four bones. at[k] is the point in the space of
// bone k times its weight, and the weight itself: the place in the world is the
// sum of at[k] times the matrix of that bone. The largest weight comes first.
struct Follow
{
    std::array<std::array<float,4>,4> at{};
    std::array<std::uint16_t,4> bone{};
};

struct Surface
{
    std::vector<Follow> points;
    std::vector<std::uint32_t> triangles;
};

struct Rule
{
    float grid = .016f, error = .002f;  // metres
    std::uint32_t most = 9000;          // triangles
};

using Matrix = std::array<float,16>;    // four rows, for row vectors

inline void place(const Follow* points, std::size_t count, const Matrix* bones, Point* out)
{
    for (std::size_t i=0; i<count; ++i)
    {
        const Follow& p = points[i];
        __m128 sum = _mm_setzero_ps();
        for (int k=0; k<4 && p.at[k][3]>0.f; ++k)
        {
            const float* m = bones[p.bone[k]].data();
            const __m128 v = _mm_loadu_ps(p.at[k].data());
            sum = _mm_add_ps(sum, _mm_mul_ps(_mm_shuffle_ps(v,v,0x00), _mm_loadu_ps(m)));
            sum = _mm_add_ps(sum, _mm_mul_ps(_mm_shuffle_ps(v,v,0x55), _mm_loadu_ps(m+4)));
            sum = _mm_add_ps(sum, _mm_mul_ps(_mm_shuffle_ps(v,v,0xaa), _mm_loadu_ps(m+8)));
            sum = _mm_add_ps(sum, _mm_mul_ps(_mm_shuffle_ps(v,v,0xff), _mm_loadu_ps(m+12)));
        }
        float xyz[4];
        _mm_storeu_ps(xyz, sum);
        out[i] = {xyz[0],xyz[1],xyz[2]};
    }
}

// The point at a + (b-a)*u + (c-a)*v of a triangle. The sum over the bones is
// linear, so this lies on the triangle in every pose, as long as no more than
// four bones are involved. Beyond that the smallest weights go.
inline Follow blend(const Follow& a, const Follow& b, const Follow& c, float u, float v)
{
    struct Part { std::array<float,4> at; std::uint16_t bone; };
    std::array<Part,12> parts;
    std::size_t n = 0;
    const auto add = [&](const Follow& from, float share) {
        if (!(share>0.f)) return;
        for (int k=0; k<4 && from.at[k][3]>0.f; ++k)
        {
            std::size_t j = 0;
            while (j<n && parts[j].bone!=from.bone[k]) ++j;
            if (j==n) parts[n++] = {{},from.bone[k]};
            for (int x=0; x<4; ++x) parts[j].at[x] += from.at[k][x]*share;
        }
    };
    add(a,1.f-u-v);
    add(b,u);
    add(c,v);
    float total = 0.f;
    std::size_t strongest = 0;
    for (; strongest<4 && strongest<n; ++strongest)
    {
        for (std::size_t j=strongest+1; j<n; ++j)
            if (parts[j].at[3]>parts[strongest].at[3]) std::swap(parts[j],parts[strongest]);
        total += parts[strongest].at[3];
    }
    Follow out;
    if (!(total>0.f)) return out;
    for (std::size_t j=0; j<strongest; ++j)
    {
        for (int x=0; x<4; ++x) out.at[j][x] = parts[j].at[x]/total;
        out.bone[j] = parts[j].bone;
    }
    return out;
}

// Simplify is called as (out, triangles, places, target indices, error) and
// returns the number of indices it wrote; the viewer hands in meshoptimizer.
template<class Simplify>
Surface person(const Surface& in, const Matrix* rest, Rule rule, Simplify simplify)
{
    Surface out;
    const std::size_t count = in.points.size();
    if (!count || in.triangles.size()<3) return out;
    std::vector<Point> places(count);
    place(in.points.data(), count, rest, places.data());

    // The box, without places no person reaches: a broken piece must not
    // stretch the grid. What lies outside is left out.
    constexpr float reach = 16.f;
    Point lo{1e9f,1e9f,1e9f}, hi{-1e9f,-1e9f,-1e9f};
    const auto reachable = [&](const Point& p) {
        return std::abs(p[0])<reach && std::abs(p[1])<reach && std::abs(p[2])<reach; // false for NaN
    };
    std::vector<std::uint32_t> used;
    used.reserve(in.triangles.size());
    for (std::size_t i=0; i+2<in.triangles.size(); i+=3)
    {
        const auto* t = &in.triangles[i];
        if (t[0]>=count || t[1]>=count || t[2]>=count ||
            !reachable(places[t[0]]) || !reachable(places[t[1]]) || !reachable(places[t[2]])) continue;
        for (int j=0; j<3; ++j)
        {
            used.push_back(t[j]);
            for (int k=0; k<3; ++k)
            {
                lo[k] = std::min(lo[k],places[t[j]][k]);
                hi[k] = std::max(hi[k],places[t[j]][k]);
            }
        }
    }
    if (used.empty()) return out;

    // Small people get a grid of their size, very large ones one that fits.
    const float size = std::max({hi[0]-lo[0],hi[1]-lo[1],hi[2]-lo[2]});
    float grid = rule.grid*std::clamp(size/1.f,.3f,1.f);
    std::array<int,3> n;
    std::size_t cells;
    for (;;)
    {
        for (int k=0; k<3; ++k) n[k] = int((hi[k]-lo[k])/grid)+5;
        cells = std::size_t(n[0])*n[1]*n[2];
        if (cells<=8000000u) break;
        grid *= 1.25f;
    }
    const float scale = grid/rule.grid;
    for (int k=0; k<3; ++k) lo[k] -= 2.f*grid;
    const auto cell = [&](int x, int y, int z) { return (std::size_t(z)*n[1]+y)*n[0]+x; };

    // 1. The touched cells, each with a few points of the surfaces in it.
    struct Sample { Point at; std::uint32_t triangle; float u, v; };
    struct Touched { std::uint32_t cell = 0, count = 0; std::array<Sample,12> samples; };
    std::vector<std::int32_t> index(cells,-1);
    std::vector<Touched> touched;
    for (std::uint32_t t=0; t<used.size(); t+=3)
    {
        const Point &a = places[used[t]], &b = places[used[t+1]], &c = places[used[t+2]];
        float longest = 0.f;
        for (int k=0; k<3; ++k)
            longest = std::max({longest,std::abs(a[k]-b[k]),std::abs(b[k]-c[k]),std::abs(c[k]-a[k])});
        const int steps = int(longest/(grid*.45f))+1;
        for (int i=0; i<=steps; ++i)
            for (int j=0; i+j<=steps; ++j)
            {
                Sample s{{},t,float(i)/steps,float(j)/steps};
                std::size_t at = 0;
                for (int k=2; k>=0; --k)
                {
                    s.at[k] = a[k]+(b[k]-a[k])*s.u+(c[k]-a[k])*s.v;
                    at = at*n[k]+std::size_t(std::clamp(int((s.at[k]-lo[k])/grid),1,n[k]-2));
                }
                if (index[at]<0)
                {
                    index[at] = std::int32_t(touched.size());
                    touched.emplace_back().cell = std::uint32_t(at);
                }
                auto& home = touched[index[at]];
                if (home.count<home.samples.size()) home.samples[home.count++] = s;
            }
    }

    // 2. What the outside reaches. All other cells are inside or touched.
    std::vector<std::uint8_t> outside(cells);
    std::vector<std::uint32_t> open{0};
    outside[0] = 1;
    while (!open.empty())
    {
        const std::uint32_t at = open.back();
        open.pop_back();
        const std::array<int,3> x{int(at%n[0]),int(at/n[0]%n[1]),int(at/n[0]/n[1])};
        std::size_t stride = 1;
        for (int k=0; k<3; stride*=n[k++])
            for (const int step:{-1,1})
            {
                if (x[k]+step<0 || x[k]+step>=n[k]) continue;
                const std::size_t next = step<0 ? at-stride : at+stride;
                if (outside[next] || index[next]>=0) continue;
                outside[next] = 1;
                open.push_back(std::uint32_t(next));
            }
    }

    // 3. The boundary, its corners on the surfaces.
    std::vector<Sample> corners;
    std::unordered_map<std::size_t,std::uint32_t> known;
    known.reserve(touched.size()*2);
    std::vector<std::uint32_t> skin;
    const auto corner = [&](int x, int y, int z) {
        const auto [it,fresh] = known.try_emplace(cell(x,y,z),std::uint32_t(corners.size()));
        if (!fresh) return it->second;
        const Point p{lo[0]+x*grid,lo[1]+y*grid,lo[2]+z*grid};
        const Sample* best = nullptr;
        float least = 1e30f;
        for (int k=0; k<8; ++k)
        {
            const std::int32_t home = index[cell(x-(k&1),y-(k>>1&1),z-(k>>2))];
            if (home<0) continue;
            const auto& from = touched[home];
            for (std::uint32_t j=0; j<from.count; ++j)
            {
                const Point& q = from.samples[j].at;
                const float d = (q[0]-p[0])*(q[0]-p[0])+(q[1]-p[1])*(q[1]-p[1])+(q[2]-p[2])*(q[2]-p[2]);
                if (d<least) { least = d; best = &from.samples[j]; }
            }
        }
        corners.push_back(*best); // a corner always belongs to a touched cell
        return it->second;
    };
    for (const auto& home:touched)
    {
        const std::array<int,3> x{int(home.cell%n[0]),int(home.cell/n[0]%n[1]),int(home.cell/n[0]/n[1])};
        for (int k=0; k<3; ++k)
            for (int side=0; side<2; ++side)
            {
                auto y = x;
                y[k] += side ? 1 : -1;
                if (!outside[cell(y[0],y[1],y[2])]) continue;
                std::array<std::uint32_t,4> q;
                for (int j=0; j<4; ++j)
                {
                    auto g = x;
                    g[k] += side;
                    g[(k+1)%3] += j==1 || j==2;
                    g[(k+2)%3] += j>=2;
                    q[j] = corner(g[0],g[1],g[2]);
                }
                if (!side) std::swap(q[1],q[3]);
                skin.insert(skin.end(),{q[0],q[1],q[2],q[0],q[2],q[3]});
            }
    }

    // Corners in one place become one, and a triangle is kept once.
    const float same = grid*.02f;
    const auto box = [&](float v, int step) { return std::int64_t(std::floor(v/(same*2.f)))+step; };
    const auto key = [](std::int64_t x, std::int64_t y, std::int64_t z) {
        return std::uint64_t(x)*73856093u^std::uint64_t(y)*19349663u^std::uint64_t(z)*83492791u;
    };
    std::vector<std::uint32_t> joined(corners.size());
    std::vector<std::uint32_t> first;
    std::unordered_multimap<std::uint64_t,std::uint32_t> places_in;
    places_in.reserve(corners.size()*2);
    for (std::uint32_t i=0; i<corners.size(); ++i)
    {
        const Point& p = corners[i].at;
        bool found = false;
        for (int s=0; s<27 && !found; ++s)
        {
            auto [it,end] = places_in.equal_range(key(box(p[0],s%3-1),box(p[1],s/3%3-1),box(p[2],s/9-1)));
            for (; it!=end && !found; ++it)
            {
                const Point& q = corners[first[it->second]].at;
                found = std::abs(p[0]-q[0])<=same && std::abs(p[1]-q[1])<=same && std::abs(p[2]-q[2])<=same;
                if (found) joined[i] = it->second;
            }
        }
        if (found) continue;
        joined[i] = std::uint32_t(first.size());
        places_in.emplace(key(box(p[0],0),box(p[1],0),box(p[2],0)),joined[i]);
        first.push_back(i);
    }
    struct Hash
    {
        std::size_t operator()(const std::array<std::uint32_t,3>& t) const
        { return (std::size_t(t[0])*1000003u^t[1])*1000033u^t[2]; }
    };
    std::unordered_set<std::array<std::uint32_t,3>,Hash> seen;
    seen.reserve(skin.size()/3);
    std::vector<std::uint32_t> kept;
    kept.reserve(skin.size());
    for (std::size_t i=0; i<skin.size(); i+=3)
    {
        const std::array<std::uint32_t,3> t{joined[skin[i]],joined[skin[i+1]],joined[skin[i+2]]};
        if (t[0]==t[1] || t[1]==t[2] || t[0]==t[2]) continue;
        auto sorted = t;
        std::sort(sorted.begin(),sorted.end());
        if (seen.insert(sorted).second) kept.insert(kept.end(),t.begin(),t.end());
    }
    if (kept.empty()) return out;

    // 4. Simplified.
    std::vector<std::array<float,4>> at(first.size());
    for (std::size_t i=0; i<first.size(); ++i)
    {
        const Point& p = corners[first[i]].at;
        at[i] = {p[0],p[1],p[2],1.f};
    }
    std::vector<std::uint32_t> result(kept.size());
    std::size_t left = simplify(result,kept,at,std::size_t(24),rule.error*scale);
    if (left>std::size_t(rule.most)*3u)
        left = simplify(result,kept,at,std::size_t(rule.most)*3u,grid*4.f);
    if (left<3 || left>result.size() || left%3) return out;
    result.resize(left);

    std::vector<std::int32_t> number(first.size(),-1);
    out.triangles.reserve(left);
    for (const std::uint32_t v:result)
    {
        if (number[v]<0)
        {
            number[v] = std::int32_t(out.points.size());
            const Sample& s = corners[first[v]];
            out.points.push_back(blend(in.points[used[s.triangle]],in.points[used[s.triangle+1]],
                                       in.points[used[s.triangle+2]],s.u,s.v));
        }
        out.triangles.push_back(std::uint32_t(number[v]));
    }
    return out;
}
}
