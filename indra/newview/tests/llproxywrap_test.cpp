// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// The closed skin of a person for the shadows under lamps (llproxywrap.h). No viewer, no OpenGL:
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -I indra/newview indra/newview/tests/llproxywrap_test.cpp -o test && ./test
#include "llproxywrap.h"

#include <cstdio>
#include <limits>

using namespace llproxy::wrap;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static const Matrix still{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};

// turned by an angle about the x axis through the height z
static Matrix bent(float angle, float z)
{
    const float c = std::cos(angle), s = std::sin(angle);
    return {1,0,0,0, 0,c,s,0, 0,-s,c,0, 0,z*s,z-z*c,1};
}

static Follow on(Point p, std::uint16_t bone)
{
    Follow f;
    f.at[0] = {p[0],p[1],p[2],1.f};
    f.bone[0] = bone;
    return f;
}

static void triangle(Surface& s, std::array<Point,3> p, std::uint16_t bone)
{
    for (const auto& q:p)
    {
        s.triangles.push_back(std::uint32_t(s.points.size()));
        s.points.push_back(on(q,bone));
    }
}

// a tube without ends, or closed below
static void tube(Surface& s, float x, float low, float high, float radius, std::uint16_t bone, bool closed)
{
    const int around = 24, rows = 12;
    const auto at = [&](int i, int j) {
        const float a = 6.2831853f*float(i%around)/around;
        return Point{x+radius*std::cos(a),radius*std::sin(a),low+(high-low)*float(j)/rows};
    };
    for (int i=0; i<around; ++i)
    {
        for (int j=0; j<rows; ++j)
        {
            triangle(s,{at(i,j),at(i+1,j),at(i+1,j+1)},bone);
            triangle(s,{at(i,j),at(i+1,j+1),at(i,j+1)},bone);
        }
        if (closed) triangle(s,{Point{x,0.f,low},at(i,0),at(i+1,0)},bone);
    }
}

// the shadow on a wall, one point for each 4 mm, seen from an angle about the upright axis
struct Shadow
{
    static constexpr int n = 400;
    std::vector<char> at = std::vector<char>(n*n);
    Shadow(const Surface& s, const std::vector<Matrix>& bones, float angle)
    {
        std::vector<Point> p(s.points.size());
        place(s.points.data(),p.size(),bones.data(),p.data());
        const float c = std::cos(angle), d = std::sin(angle);
        for (std::size_t i=0; i+2<s.triangles.size(); i+=3)
        {
            float x[3], y[3];
            for (int k=0; k<3; ++k)
            {
                const Point& q = p[s.triangles[i+k]];
                x[k] = (q[0]*c+q[1]*d)*250.f+n/2;
                y[k] = q[2]*250.f+40.f;
            }
            const float area = (x[1]-x[0])*(y[2]-y[0])-(x[2]-x[0])*(y[1]-y[0]);
            if (std::abs(area)<1e-9f) continue;
            for (int b=std::max(0,int(std::min({y[0],y[1],y[2]}))); b<=std::min(n-1,int(std::max({y[0],y[1],y[2]}))); ++b)
                for (int a=std::max(0,int(std::min({x[0],x[1],x[2]}))); a<=std::min(n-1,int(std::max({x[0],x[1],x[2]}))); ++a)
                {
                    const float px = float(a)+.5f-x[0], py = float(b)+.5f-y[0];
                    const float u = (px*(y[2]-y[0])-(x[2]-x[0])*py)/area, v = ((x[1]-x[0])*py-px*(y[1]-y[0]))/area;
                    if (u>=-1e-4f && v>=-1e-4f && u+v<=1.0001f) at[b*n+a] = 1;
                }
        }
    }
    // the points well inside this shadow that the other one lacks
    int lacking(const Shadow& other) const
    {
        int count = 0;
        for (int y=2; y<n-2; ++y)
            for (int x=2; x<n-2; ++x)
            {
                bool inside = !other.at[y*n+x];
                for (int j=-2; inside && j<=2; ++j)
                    for (int i=-2; inside && i<=2; ++i) inside = at[(y+j)*n+x+i]!=0;
                count += inside;
            }
        return count;
    }
    int size() const { return int(std::count(at.begin(),at.end(),1)); }
};

using List = std::vector<std::uint32_t>;
using Places = std::vector<std::array<float,4>>;
static std::size_t all(List& out, const List& in, const Places&, std::size_t, float) { out = in; return in.size(); }

int main()
{
    const Rule rule{.016f,.002f,1000000};
    const std::vector<Matrix> rest{still,still};
    const std::vector<Matrix> pose{still,bent(.6f,.1f)};

    {   // A leg and a foot that end 6 mm apart: the skin has no gap there, standing or with the ankle bent.
        Surface worn, whole;
        tube(worn,0.f,.106f,.6f,.05f,0,false);
        tube(worn,0.f,0.f,.1f,.05f,1,true);
        tube(whole,0.f,0.f,.6f,.05f,0,true);
        const Surface skin = person(worn,rest.data(),rule,all);
        CHECK(!skin.triangles.empty());
        for (float angle=0.f; angle<3.f; angle+=.5f)
        {
            const Shadow now(skin,rest,angle);
            CHECK(Shadow(whole,rest,angle).lacking(now)==0);
            CHECK(Shadow(worn,pose,angle).lacking(Shadow(skin,pose,angle))==0);
            CHECK(now.size()<Shadow(whole,rest,angle).size()*108/100); // and not a fat one
        }
        bool both = false;
        for (const auto& p:skin.points) both = both || p.bone[0]==1;
        CHECK(both);
    }
    {   // A cloth of loose triangles, 3 mm apart: closed.
        Surface cloth, whole;
        for (int i=0; i<40; ++i)
            for (int j=0; j<40; ++j)
            {
                const float x = -.4f+float(i)*.02f, z = .1f+float(j)*.02f;
                triangle(cloth,{Point{x,0.f,z},Point{x+.017f,0.f,z},Point{x+.017f,0.f,z+.017f}},0);
                triangle(cloth,{Point{x,0.f,z+.003f},Point{x+.014f,0.f,z+.017f},Point{x,0.f,z+.017f}},0);
            }
        triangle(whole,{Point{-.4f,0.f,.1f},Point{.397f,0.f,.1f},Point{.397f,0.f,.897f}},0);
        triangle(whole,{Point{-.4f,0.f,.1f},Point{.397f,0.f,.897f},Point{-.4f,0.f,.897f}},0);
        const Surface skin = person(cloth,rest.data(),rule,all);
        const Shadow full(whole,rest,0.f);
        CHECK(full.lacking(Shadow(cloth,rest,0.f))>0 || full.size()>Shadow(cloth,rest,0.f).size());
        CHECK(full.lacking(Shadow(skin,rest,0.f))==0);
    }
    {   // Two legs side by side stay two.
        Surface legs;
        tube(legs,-.08f,0.f,.6f,.05f,0,true);
        tube(legs,.08f,0.f,.6f,.05f,1,true);
        const Surface skin = person(legs,rest.data(),rule,all);
        int mixed = 0;
        for (std::size_t i=0; i<skin.triangles.size(); i+=3)
            mixed += skin.points[skin.triangles[i]].bone[0]!=skin.points[skin.triangles[i+1]].bone[0] ||
                     skin.points[skin.triangles[i]].bone[0]!=skin.points[skin.triangles[i+2]].bone[0];
        CHECK(!skin.triangles.empty() && mixed==0);
    }
    {   // What lies inside, as a body under its clothes, is not in the skin. No triangle comes twice.
        Surface dressed;
        tube(dressed,0.f,.1f,.5f,.05f,1,true);
        tube(dressed,0.f,0.f,.6f,.12f,0,true);
        for (int i=0; i<24; ++i) // the lid
        {
            const float b = 6.2831853f*float(i)/24, c = 6.2831853f*float(i+1)/24;
            triangle(dressed,{Point{0.f,0.f,.6f},Point{.12f*std::cos(b),.12f*std::sin(b),.6f},Point{.12f*std::cos(c),.12f*std::sin(c),.6f}},0);
        }
        const Surface skin = person(dressed,rest.data(),rule,all);
        bool inner = false;
        for (const auto& p:skin.points) inner = inner || p.bone[0]==1;
        CHECK(!skin.triangles.empty() && !inner);
        Surface cloth;
        triangle(cloth,{Point{-.2f,0.f,.1f},Point{.2f,0.f,.1f},Point{.2f,0.f,.5f}},0);
        const Surface sheet = person(cloth,rest.data(),rule,all);
        std::vector<std::array<std::uint32_t,3>> each;
        for (std::size_t i=0; i<sheet.triangles.size(); i+=3)
        {
            each.push_back({sheet.triangles[i],sheet.triangles[i+1],sheet.triangles[i+2]});
            std::sort(each.back().begin(),each.back().end());
        }
        std::sort(each.begin(),each.end());
        CHECK(!each.empty() && std::adjacent_find(each.begin(),each.end())==each.end());
    }
    {   // Broken triangles are left out and change nothing.
        Surface good, bad;
        tube(good,0.f,0.f,.6f,.05f,0,true);
        bad = good;
        const float none = std::numeric_limits<float>::quiet_NaN();
        triangle(bad,{Point{none,0.f,0.f},Point{0.f,0.f,.1f},Point{0.f,.1f,0.f}},0);
        triangle(bad,{Point{5000.f,0.f,0.f},Point{0.f,0.f,.1f},Point{0.f,.1f,0.f}},0);
        bad.triangles.insert(bad.triangles.end(),{0u,1u,~0u});
        const Surface a = person(good,rest.data(),rule,all), b = person(bad,rest.data(),rule,all);
        CHECK(a.triangles==b.triangles && a.points.size()==b.points.size());
        CHECK(person(Surface{},rest.data(),rule,all).triangles.empty());
        Surface only;
        triangle(only,{Point{none,0.f,0.f},Point{none,0.f,.1f},Point{0.f,.1f,none}},0);
        CHECK(person(only,rest.data(),rule,all).triangles.empty());
    }
    {   // First as exact as asked; only what is still too many goes further. Bad answers give no skin.
        Surface leg;
        tube(leg,0.f,0.f,1.2f,.05f,0,true);
        std::vector<std::pair<std::size_t,float>> asked;
        const auto few = [&](List& out, const List& in, const Places&, std::size_t target, float error) {
            asked.push_back({target,error});
            const std::size_t left = std::min<std::size_t>(in.size(),asked.size()==1 ? 3000 : target);
            std::copy_n(in.begin(),left,out.begin());
            return left;
        };
        const Surface skin = person(leg,rest.data(),Rule{.016f,.002f,500},few);
        CHECK(asked.size()==2 && asked[0].second==.002f && asked[1].first==1500 && asked[1].second>.002f);
        CHECK(skin.triangles.size()==1500);
        asked.clear();
        CHECK(person(leg,rest.data(),Rule{.016f,.002f,1000},few).triangles.size()==3000 && asked.size()==1);
        CHECK(person(leg,rest.data(),rule,[](List&,const List&,const Places&,std::size_t,float) { return std::size_t(0); }).triangles.empty());
        CHECK(person(leg,rest.data(),rule,[](List&,const List& in,const Places&,std::size_t,float) { return in.size()+3; }).triangles.empty());
    }
    {   // A point between three others lies between them in every pose, with the bones of all.
        Follow a, b;
        a.at = {{{.3f,.06f,.12f,.6f},{.2f,.04f,.08f,.4f},{},{}}};
        a.bone = {0,1,0,0};
        b = on({.1f,.7f,.3f},2);
        const Follow c = on({.4f,.1f,.9f},1);
        const std::vector<Matrix> bones{bent(.3f,.2f),bent(-.8f,.1f),bent(1.1f,.5f)};
        const Follow m = blend(a,b,c,.25f,.35f);
        std::array<Follow,4> f{a,b,c,m};
        std::array<Point,4> p;
        place(f.data(),4,bones.data(),p.data());
        for (int k=0; k<3; ++k) CHECK(std::abs(p[3][k]-(p[0][k]*.4f+p[1][k]*.25f+p[2][k]*.35f))<1e-6f);
        CHECK(m.at[0][3]>=m.at[1][3] && m.at[1][3]>=m.at[2][3] && std::abs(m.at[0][3]+m.at[1][3]+m.at[2][3]-1.f)<1e-6f);
        // six bones: the four strongest stay, and the weights add up to one again
        Follow x, y;
        x.at = {{{0,0,0,.4f},{0,0,0,.3f},{0,0,0,.2f},{0,0,0,.1f}}};
        x.bone = {0,1,2,3};
        y.at = {{{0,0,0,.6f},{0,0,0,.4f},{},{}}};
        y.bone = {4,5,0,0};
        const Follow z = blend(x,y,y,.5f,0.f);
        float sum = 0.f;
        for (const auto& at:z.at) sum += at[3];
        CHECK(std::abs(sum-1.f)<1e-6f && z.bone[0]==4 && z.at[3][3]>0.f);
    }
    if (!failures) std::printf("ok\n");
    return failures!=0;
}
