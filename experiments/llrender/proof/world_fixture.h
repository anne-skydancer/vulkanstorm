// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../core/world_draws.h"
#include "../gl46/raster.h"

// Adapts the M3 scene's six bind-space mesh ranges to one immutable M4
// snapshot. Neither reference commands nor shader constants are borrowed
// from the produced view lists. The streams share one palette and atlas.
namespace world_fixture
{
using namespace render;
using Draw=gl46::RasterPass::Draw;
using Vertex=std::array<float,16>;
using Params=std::array<std::array<float,4>,18>;

class Producer
{
    scene::Builder builder;
    std::array<scene::Instance,6> objects{};
    std::array<world::Range,6> ranges{};
    unsigned indexCount{};

    static world::Planes frustum(const Params& src, unsigned base)
    {
        world::Planes planes{};
        for (unsigned i=0;i<6;++i)
            for (unsigned k=0;k<4;++k)
                planes[i][k]=double(src[base+3][k])+(i%2 ? -1 : 1)*double(src[base+i/2][k]);
        return planes;
    }
public:
    Producer(const std::array<Draw,6>& source,std::span<const Vertex> vertices,
             std::span<const unsigned> indices)
    {
        indexCount=scene::index(indices.size());
        for (unsigned i=0;i<objects.size();++i)
        {
            auto& o=objects[i];
            o.key={i+1,1};
            o.type=1;
            o.enabled=true;
            o.casts=i<4;
            o.avatar=i==1;
            o.rigged=o.attached=i==2;
            if (o.rigged) o.skeleton={2,1};
            // Dynamic bounds cannot be inferred from the undeformed input.
            o.unknownBounds=o.avatar || o.rigged;
            if (o.avatar) o.joints={{0,-1,{}},{1,0,{}}};
            const auto [first,n]=source[i];
            scene::require(n && std::uint64_t(first)+n<=indexCount);
            ranges[i]={first,n};
            auto& m=o.surfaces.emplace_back();
            m.family=scene::Family::pbr;
            m.coverage=i>=4?scene::Coverage::blend:i==1?scene::Coverage::mask:scene::Coverage::solid;
            m.base={1,1,1,1};
            m.indices=n;
            m.texture=1;
            unsigned imin=scene::none,imax=0;
            for (auto v:indices.subspan(first,n))
            {
                scene::require(v<vertices.size());
                for (int k=0;k<3;++k)
                {
                    const float x=vertices[v][k];
                    if (imin==scene::none || x<o.low[k]) o.low[k]=x;
                    if (imin==scene::none || x>o.high[k]) o.high[k]=x;
                }
                imin=std::min(v,imin); imax=std::max(v,imax);
            }
            m.vertices=imax-imin+1;
        }
    }

    void publish(unsigned tick, unsigned mode, const Params& params, Receipt use,
                 const gl46::RasterQueue::Table& table, gl46::RasterPass& camera,
                 gl46::RasterPass& sun, gl46::RasterPass& pre, gl46::RasterPass& post)
    {
        scene::Input input{};
        input.world=true; input.tick=tick;
        input.width=unsigned(params[14][0]); input.height=unsigned(params[14][1]);
        input.views={{1,{},false,false,true,{1}},{2,{},false,true,false,{1}}};
        input.objects.assign(objects.begin(),objects.end());
        input.objects[2].enabled=!(mode&1);
        input.objects[3].enabled=!(mode&2);
        input.objects[4].enabled=input.objects[5].enabled=!(mode&8);
        input.objects[1].surfaces[0].cutoff=params[16][1];
        // The GL pass uses the original packed two-joint rows. Snapshot the
        // corresponding local translations here for pose identity tests.
        auto& root=input.objects[1].joints;
        for (unsigned j=0;j<2;++j)
            for (int k=0;k<3;++k)
                root[j].local.position[k]=params[8+3*j+k][3]-(j==0?0.f:params[8+k][3]);
        const float angle=std::atan2(params[12][0],params[11][0])*.5f;
        root[1].local.rotation={0,0,std::sin(angle),std::cos(angle)};
        auto f=builder.publish(std::move(input));
        scene::require(f->poses.size()==1 && f->unresolved.empty());
        const world::Layout layout{table.at("vertices"),table.at("indices"),table.at("atlas"),1};
        std::vector<std::optional<world::Binding>> bindings;
        scene::List order;
        for (const auto& d:f->draws)
        {
            if (d.object==1 || d.object==2) scene::require(d.pose==0);
            bindings.push_back(world::Binding{objects[d.object].key,0,layout,ranges[d.object],indexCount});
            if (mode&4) order.push_back(6-d.object);
        }
        auto snapshot=world::freeze(f,use,std::move(bindings));
        const auto eye=frustum(params,0),light=frustum(params,4);
        const world::Plane water{0,1,0,-double(params[16][0])};
        const auto main=world::compile(snapshot,{0,eye,{0,0,-1,0},water,params[16][2]>0,order});
        const auto caster=world::compile(snapshot,{1,light,{0,0,-1,0},water,false});
        scene::require(main.pending.empty() && caster.pending.empty() && caster.transmission.draws.empty());
        scene::require(main.culled==unsigned(!(mode&2)) && !caster.culled);
        const auto lower=[&](gl46::RasterPass& cmd,const world::Stream& stream) {
            scene::require(stream.batches.empty() ||
                (stream.batches.size()==1 && stream.batches.front().layout==layout));
            cmd.draws.clear();
            for (const auto id:stream.draws)
            {
                const auto& range=snapshot->bindings[id]->range;
                cmd.draws.push_back({range.first,range.count});
            }
            cmd.indirect=true;
        };
        lower(camera,main.solid);
        lower(sun,caster.solid);
        lower(pre,main.beforeWater);
        lower(post,main.afterWater);
    }
};
}
