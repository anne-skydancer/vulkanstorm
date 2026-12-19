// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../gl46/mixed_queue.h"
#include <fstream>
#include <sstream>
#include <iostream>

using namespace render;
using namespace render::gl46;
using Index=scene::Index;
using V=scene::Vec3;
using Vertex=std::array<float,20>;
using Weights=std::array<float,4>;
using Pose=MixedQueue::Joints;
using namespace std::chrono;
static_assert(sizeof(Vertex)==MixedQueue::vertexBytes);
static void check(bool valid,int line)
{
    if (!valid) throw std::runtime_error("mixed world line "+std::to_string(line));
}
#define CHECK(...) check(bool((__VA_ARGS__)),__LINE__)

static std::string read(const std::string& path)
{
    std::ifstream input(path);
    CHECK(input);
    std::ostringstream s;
    s<<input.rdbuf();
    return s.str();
}

template<class T> void load(std::ifstream& in,T& a)
{
    in.read(reinterpret_cast<char*>(a.data()),std::streamsize(std::span(a).size_bytes()));
}
template<class T> struct Mesh
{
    std::vector<T> pts;
    std::vector<Index> ix;
    void readMesh(std::ifstream& in)
    {
        std::array<unsigned,2> counts;
        load(in,counts);
        CHECK(counts[0] && counts[0]<=2000000 && counts[1] && counts[1]<=6000000 && counts[1]%3==0);
        pts.resize(counts[0]); ix.resize(counts[1]);
        load(in,pts); load(in,ix);
        for (auto& v:pts) scene::check(v);
        for (auto i:ix) CHECK(i<pts.size());
    }
};
struct Geometry
{
    Handle vertices,indices;
    Index nv{},ni{};
    V low{},high{};
    void upload(std::ifstream& in,RasterQueue& mesh)
    {
        Mesh<Vertex> data;
        data.readMesh(in);
        nv=scene::index(data.pts.size());
        ni=scene::index(data.ix.size());
        for (int k=0;k<3;++k) low[k]=high[k]=data.pts[0][k];
        for (auto& v:data.pts) for (int k=0;k<3;++k)
        {
            low[k]=std::min(low[k],v[k]); high[k]=std::max(high[k],v[k]);
        }
        vertices=mesh.immutable(std::as_bytes(std::span(data.pts)));
        indices=mesh.immutable(std::as_bytes(std::span(data.ix)));
    }
    void release(Device& d)
    {
        d.retire(vertices); d.retire(indices);
    }
};

// One CPU pose for both reduced components. The same palette is consumed
// by the beauty vertex shader. No lamp or camera loop invokes this code.
static V pose(const Weights& v,const Pose& rows)
{
    V result;
    for (unsigned j=0;j<3;++j)
    {
        const auto dot=[&](auto& r) { return v[0]*r[0]+v[1]*r[1]+v[2]*r[2]+r[3]; };
        const float a=dot(rows[j]),b=dot(rows[j+3]);
        result[j]=a+(b-a)*v[3];
    }
    return result;
}
struct Reduced
{
    world::ProxyBuffer buffer;
    std::vector<V> points;
    std::vector<Index> indices;
    void publish(const world::World& source,const Pose& joints,const std::array<Mesh<Weights>,2>& recipe)
    {
        points.clear(); indices.clear();
        const auto& r=source->use;
        buffer={source,r.serial,{r.epoch,UINT64_MAX-r.serial*2},{r.epoch,UINT64_MAX-r.serial*2-1},0,{}};
        for (unsigned i=0;i<2;++i)
        {
            const auto first=scene::index(points.size());
            auto& part=buffer.parts.emplace_back();
            part.owner={7+i,1};
            for (const auto& v:recipe[i].pts)
            {
                const auto p=pose(v,joints);
                if (points.size()==first) part.low=part.high=p;
                for (int j=0;j<3;++j)
                {
                    part.low[j]=std::min(part.low[j],p[j]); part.high[j]=std::max(part.high[j],p[j]);
                }
                points.push_back(p);
            }
            part.range=world::append(indices,recipe[i].ix,int(first),scene::index(points.size()));
        }
        buffer.indexCount=scene::index(indices.size());
    }
};

enum Map : unsigned { Base=1,Cutout,Normal,Orm,Gloss,Emit,Cookie,Lobe };
static constexpr texture::Space raw=texture::Space::linear;
static texture::Request stage(texture::Stream& stream,unsigned slot,unsigned rev)
{
    constexpr unsigned size=32;
    const texture::Request request{{slot,1},rev,size,size,0,1,raw};
    using Pixel=std::array<unsigned char,4>;
    std::array<Pixel,size*size> bytes{};
    for (unsigned y=0;y<size;++y) for (unsigned x=0;x<size;++x)
    {
        auto& p=bytes[x+y*size];
        const bool alt=bool((x/4+y/4)%2);
        switch (slot)
        {
        case Base: p=alt?Pixel{218,188,153,255}:Pixel{167,145,128,255}; break;
        case Cutout: p={158,204,135,static_cast<unsigned char>(alt==(rev==1)?255:0)}; break;
        case Normal: p=alt?Pixel{144,119,252,174}:Pixel{120,139,254,208}; break;
        case Orm: p=rev==1?Pixel{211,187,94,255}:Pixel{169,117,181,255}; break;
        case Gloss: p={119,161,188,77}; break;
        case Emit: p=rev==1?Pixel{63,51,60,255}:Pixel{215,90,155,255}; break;
        case Cookie: p=alt==(rev==1)?Pixel{240,152,125,255}:Pixel{127,205,225,172}; break;
        case Lobe:
            p.fill(static_cast<unsigned char>(255*std::pow((x+.5)/size,1+y*.75)));
            break;
        default: throw std::invalid_argument("image slot");
        }
    }
    CHECK(stream.request(request) && stream.accept(request,0,4*size,
          {reinterpret_cast<const std::uint8_t*>(bytes.data()),sizeof(bytes)}));
    return request;
}

struct Fixture
{
    scene::Builder builder;
    scene::Input s;
    std::array<Geometry,8> meshes{};
    Pose joints{};
    std::array<Mesh<Weights>,2> reduced;
    unsigned current=scene::none;
    Fixture(std::ifstream& in,RasterQueue& mesh)
    {
        std::array<unsigned,2> header;
        load(in,header);
        CHECK(header[0]==0x4d495831 && header[1]==6);
        for (unsigned i=0;i<6;++i) meshes[i].upload(in,mesh);
        s.width=256; s.height=192; s.world=true;
        s.views={{1,{},false,false,true,{1}},{2,{},false,false,true,{1}}};
        s.objects.resize(10);
        for (unsigned i=0;i<s.objects.size();++i)
        {
            auto& o=s.objects[i];
            o.key={1+i,1}; o.enabled=true; o.type=1;
            if (i>=8)
            {
                const auto colour=i==8?V{3.5f,2.1f,1.3f}:V{1.7f,3.8f,4.6f};
                o.lamp=scene::Lamp{i==9,true,true,colour,{},11,.14f,i==9?unsigned(Cookie):0u};
                continue;
            }
            o.avatar=i==6; o.attached=o.rigged=i==7;
            o.unknownBounds=i>=6;
            if (o.avatar) o.joints={{0,-1,{}},{1,0,{}}};
            if (o.rigged) o.skeleton={7,1};
            auto& m=o.surfaces.emplace_back();
            m.family=(i==1 || i==5 || i==7)?scene::Family::material:scene::Family::pbr;
            m.texture=i==3?Cutout:Base;
            m.coverage=i==3?scene::Coverage::mask:(i==4 || i==5)?scene::Coverage::blend:scene::Coverage::solid;
            m.cutoff=.5f; m.roughness=.69f; m.metallic=.55f; m.emissive={.11f,.07f,.05f};
            m.base={.89f,.92f,.98f,1};
            if (i==4) m.base={.16f,.67f,1,.42f};
            if (i==5) m.base={.88f,.31f,.18f,.35f};
        }
    }
    void update(std::ifstream& in,Device& d,RasterQueue& mesh,unsigned step)
    {
        constexpr unsigned sequence[]={0,1,1,1,1,1,2,2,2,3,4,5,5,5,5,5};
        if (sequence[step]!=current)
        {
            load(in,joints);
            for (auto& j:joints) scene::check(j);
            for (unsigned j=6;j<8;++j)
            {
                if (current!=scene::none) meshes[j].release(d);
                meshes[j].upload(in,mesh);
            }
            for (auto& part:reduced) part.readMesh(in);
            current=sequence[step];
        }
        for (unsigned j=0;j<8;++j)
        {
            auto& o=s.objects[j];
            o.low=meshes[j].low; o.high=meshes[j].high;
            auto& m=o.surfaces[0];
            m.vertices=meshes[j].nv; m.indices=meshes[j].ni;
        }
        for (int k=0;k<3;++k)
        {
            s.objects[6].joints[0].local.position[k]=joints[k][3];
            s.objects[6].joints[1].local.position[k]=joints[k+3][3]-joints[k][3];
        }
        const float half=.5f*std::atan2(joints[4][0],joints[3][0]);
        s.objects[6].joints[1].local.rotation={0,0,std::sin(half),std::cos(half)};
        s.views[0].eye={step?.12f:0.f,0,4.5f};
        s.views[1].eye={step?-.12f:0.f,0,-4.5f};
        s.objects[8].transform.position={step<5?1.95f:1.55f,1.63f,2.25f};
        s.objects[9].transform.position={-.82f,1.05f,-2.62f};
        if (!s.tick) { ++s.tick; mixed::publish(builder,s); }
        ++s.tick;
    }

    mixed::Submission freeze(Receipt r,texture::Stream& stream,unsigned step,
                             const std::vector<light_work::Request>* lamps=nullptr)
    {
        auto packet=mixed::publish(builder,s);
        auto frame=packet.frame;
        CHECK(frame->poses.size()==1 && frame->draws.size()==8 && frame->fixed.size()==6 && frame->moving.size()==2);
        std::array<world::Asset,8> assets;
        auto& maps=packet.maps;
        for (unsigned i=0;i<8;++i)
        {
            const auto& g=meshes[i];
            const auto& o=s.objects[i];
            const auto& m=o.surfaces[0];
            assets[i]={o.key,{m.texture,1},0,g.vertices,g.indices,{0,g.ni},g.ni,1,raw};
            auto& desc=maps[i];
            if (i!=1) desc.normal={Normal,1};
            const bool pbr=m.family==scene::Family::pbr;
            desc.packed={pbr?Orm:Gloss,1};
            if (pbr && i!=3) desc.emissive={Emit,1};
            desc.specular={.35f,.32f,.31f,.5f};
            desc.environment=.4f;
        }
        std::array<world::Consumer,2> views{};
        std::array<std::array<unsigned,8>,2> ranks{};
        for (unsigned j=0;j<views.size();++j)
        {
            auto& v=views[j];
            auto& order=ranks[j];
            // Far to near at each eye. The swapped control must change
            // only the intersecting translucent pixels.
            order[4]=j==unsigned(step==14);
            order[5]=1-order[4];
            v.camera={j,{},j?world::Plane{0,0,1,4.5}:world::Plane{0,0,-1,4.5},{0,1,0,10},false,order};
            v.lights.id=10+j; v.lights.sceneView=j;
            if (lamps) { v.lights.ordered=*lamps; continue; }
            for (unsigned i=8;i<10;++i)
            {
                light_work::Shadow a{};
                a.policy=1; a.pose=r.serial;
                auto& p=a.projection;
                p.nearDepth=.05; p.farDepth=12;
                p.margin=.0001;
                for (int k=0;k<3;++k) p.apex[k]=s.objects[i].transform.position[k];
                if (i==9) { p.forward={0,0,1}; p.right={-1,0,0}; p.tanX=p.tanY=.98; }
                for (unsigned k=0;k<6;++k) a.stamps[k]={1,6*i+k,1,0};
                v.lights.ordered.push_back({i,a});
            }
        }
        std::vector<world::Cookie> cookies;
        for (const auto& a:views[0].lights.ordered)
        {
            const auto& o=s.objects.at(a.light);
            if (o.lamp->cookie) cookies.push_back({o.key,{o.lamp->cookie,1},raw});
        }
        auto result=mixed::prepare(frame,r,stream,assets,maps,views,cookies);
        CHECK(result && (views[0].lights.ordered.empty() ||
                         result->family.lights.compositeParts==scene::List{6,7}));
        for (const auto& v:result->family.views)
            CHECK(v.solid.draws.size()==6 && v.afterWater.draws.size()==2);
        return std::move(result.value());
    }
};
