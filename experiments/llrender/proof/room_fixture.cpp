// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/newview/render_extract/mesh_packet.h"
#include <fstream>
#include <string>

using namespace render_extract;
namespace
{
constexpr float floorZ = 3576.f;
Matrix transform(Real3 centre, Real3 size)
{
    return {size[0],0,0,0, 0,size[1],0,0, 0,0,size[2],0,
            centre[0],centre[1],centre[2]+floorZ,1};
}

MeshPart cube(Real3 centre,Real3 size)
{
    MeshPart p;
    p.palette.push_back(transform(centre,size));
    for (int axis=0;axis<3;++axis)
    for (float sign:{-1.f,1.f})
    {
        const auto first=static_cast<Word>(p.vertices.size());
        for (int corner:{0,1,3,2})
        {
            Vertex v;
            v.normal[axis]=sign;
            v.uv={float(corner&1),float(corner>>1)};
            v.position[axis]=sign*.5f;
            v.position[(axis+1)%3]=sign*(v.uv[0]-.5f);
            v.position[(axis+2)%3]=v.uv[1]-.5f;
            p.vertices.push_back(v);
        }
        for (Word i:{0u,1u,2u,0u,2u,3u}) p.indices.push_back(first+i);
    }
    return p;
}

// Fill both caps, then retain the first rejected object as unknown.
// The ordinary test room stays visible. All extra geometry is off-camera.
void pressure(Sample& s, std::vector<MeshObject>& meshes, Swatches& textures)
{
    MeshBudget budget;
    for (auto& m:meshes)
        for (auto& p:m.parts)
            if (!budget.take(p.vertices.size(),p.indices.size(),p.palette.size()))
                throw std::logic_error("initial fixture too large");
    for (Word i=2;i<=swatchLimit;++i)
    {
        textures[i]=textures.at(1);
        textures[i][0]=static_cast<std::uint8_t>(i);
        textures[i][1]=static_cast<std::uint8_t>(i>>8);
    }
    MeshPart batch;
    batch.palette.push_back(transform({-4,0,0},{1,1,1}));
    for (int n=0;n<12;++n)
    {
        auto part=cube({},{});
        for (auto index:part.indices) batch.indices.push_back(index+static_cast<Word>(batch.vertices.size()));
        for (auto v:part.vertices)
        {
            v.position[1]+=float(n);
            batch.vertices.push_back(v);
        }
    }
    for (Word i=0;;++i)
    {
        auto& obj=s.objects.emplace_back();
        obj.key={100+i,1}; obj.flags=Enabled; obj.type=89;
        obj.trs.position={-4,0,floorZ};
        auto& surface=obj.faces.emplace_back();
        surface.family=3; surface.alpha=i%5==0 ? 1u : 0u;
        surface.texture=1+i%swatchLimit;
        surface.vertices=static_cast<Word>(batch.vertices.size());
        surface.indices=static_cast<Word>(batch.indices.size());
        auto& m=meshes.emplace_back();
        m.key=obj.key;
        if (!budget.take(batch.vertices.size(),batch.indices.size(),1))
        {
            m.issues=MeshLimit;
            break;
        }
        m.parts.push_back(batch);
    }
}

void generate(Word tick, unsigned jobs, bool full=false)
{
    Sample s;
    s.tick=tick; s.world=1; s.width=960; s.height=540;
    View view;
    view.eye={0,0,floorZ+1.6f}; view.at={1,0,0}; view.left={0,1,0}; view.up={0,0,1};
    view.fov=.90f; view.nearPlane=.05f; view.farPlane=64; view.aspect=16.f/9;
    s.views.push_back(view);
    std::vector<MeshObject> meshes;
    Swatches textures;
    auto& pattern=textures[1];
    for (Word y=0;y<swatchSide;++y)
    for (Word x=0;x<swatchSide;++x)
    {
        const bool solid=((x/8+y/8)%2)==0;
        pattern.insert(pattern.end(),{190,230,220,static_cast<std::uint8_t>(solid?230:0)});
    }
    auto add=[&](Word id, Real3 centre, Real3 size,Real4 color,Word alpha=0)
    {
        auto& obj=s.objects.emplace_back();
        obj.key={id,1}; obj.flags=Enabled; obj.type=89;
        obj.trs.position={centre[0],centre[1],centre[2]+floorZ};
        obj.trs.scale=size;
        Face material;
        material.family=3; material.base=color; material.alpha=alpha;
        material.roughness=.55f; material.cutoff=.5f; material.vertices=24; material.indices=36;
        obj.faces.push_back(material);
        auto& mesh=meshes.emplace_back();
        mesh.key=obj.key;
        mesh.parts.push_back(cube(centre,size));
    };
    add(1,{5,0,-.08f},{12,10,.16f},{.28f,.13f,.069f,1});
    add(2,{9,0,2.4f},{.2f,10,5},{.22f,.33f,.40f,1});
    add(3,{5,4.5f,2.4f},{9,.2f,5},{.48f,.44f,.38f,1});
    add(4,{5,-4.5f,2.4f},{9,.2f,5},{.48f,.44f,.38f,1});
    for (int k=-3;k<=3;++k)
        add(Word(20+k),{8.8f,1.3f*k,2.25f},{.15f,.12f,4.5f},{.16f,.12f,.09f,1});
    add(5,{5,1.55f,.5f},{1.4f,1.4f,1},{.12f,.33f,.36f,1});
    add(6,{5,1.55f,1.35f},{.75f,.75f,.7f},tick<5?Real4{.8f,.42f,.11f,1}:Real4{.1f,.42f,.8f,1});
    add(7,{4,1.55f,1.05f},{.06f,1.6f,2.10f},{.12f,.67f,.69f,.31f},1);
    s.objects.back().faces.front().texture=1;
    add(8,{5,-1.7f,.63f},{.85f,.85f,1.26f},{.66f,.24f,.13f,1});
    if (tick>=6) meshes.back().parts[0].vertices[0].position[0]=-.58f;
    add(9,{3,-1.f,1.7f},{.15f,.25f,.25f},{1,0,0,.2f},2);

    Object control;
    control.key={10,1}; control.flags=Avatar|Control|Enabled|BoundsUnknown; control.type=16;
    control.pose.push_back({1,-1,{}});
    const float phase=(float(tick)-3.f)*.21f;
    control.pose[0].local.position[1]=phase;
    s.objects.push_back(control);
    MeshObject owner;
    Key child{12,tick>8 ? 2u : 1u};
    owner.key=control.key; owner.kind=ControlGeometry; owner.expected={{11,1},child};
    meshes.push_back(owner);

    add(11,{5,0,1.05f},{.55f,.75f,1.6f},{.81f,.46f,.15f,1});
    s.objects.back().skeleton=control.key;
    s.objects.back().flags|=Rigged;
    meshes.back().parent=control.key;
    auto& arm=meshes.back().parts[0];
    arm.palette.push_back(transform({5,phase,1.05f},{.55f,.75f,1.6f}));
    for (auto& v:arm.vertices)
    {
        float w=v.position[2]>.0f?.90f:.10f;
        v.joints[1]=1; v.weights={1-w,w,0,0};
    }
    if (tick==7) arm.indices[0]=999; // invalid part, must decline complete control bounds
    if (tick!=8)
    {
        add(12,{5,.90f*phase,2.12f},{.51f,.54f,.54f},{.8f,.81f,.72f,1});
        meshes.back().key=s.objects.back().key=child;
        meshes.back().parent=control.key; // rigid child without an M1SP skeleton link
    }

    for (Word i=0;i<2;++i)
    {
        Object point;
        point.key={40+i,1};
        // Emitter-only records in this fixture have no physical mesh.
        point.flags=Light|Eligible;
        point.trs.position={3,i?-2.6f:2.6f,floorZ+2.7f};
        point.light.radius=7;
        point.light.color=i?Real3{.4f,1.3f,2.5f}:Real3{2.8f,1.3f,.42f};
        s.objects.push_back(point);
    }
    if (full) pressure(s,meshes,textures);
    const auto path=std::to_string(tick)+".m1";
    auto bytes=encode(std::move(s),jobs);
    std::ofstream census(path,std::ios::binary);
    census.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    if (!census) throw std::runtime_error("census output");
    std::ofstream companion(path+"g",std::ios::binary);
    writeMeshes(companion,tick,bytes,std::move(meshes),textures);
}
}

int main(int argc,char** argv)
{
    if (argc==3 && std::string(argv[2])=="--pressure")
    {
        generate(1,static_cast<unsigned>(std::stoul(argv[1])),true);
        return 0;
    }
    if (argc!=2) return 2;
    MeshBudget budget{144};
    if (!budget.take(1,0,1) || budget.take(0,0,1) || budget.take(SIZE_MAX,1,1)) return 3;
    for (Word i=1;i<=9;++i) generate(i,static_cast<unsigned>(std::stoul(argv[1])));
}
