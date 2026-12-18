// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"
#include "render_extract/mesh_source.h"
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
using namespace render_extract;

void check(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

void testJoints()
{
    Vertex v;
    LLVector4a packed;
    packed.set(0,0,0,0);
    check(!mesh_source::unpackInfluences(packed,2,v), "accepted zero influences");
    packed.set(2.5f,0,0,0);
    check(!mesh_source::unpackInfluences(packed,2,v), "accepted invalid palette index");
    packed.set(std::numeric_limits<float>::quiet_NaN(),0,0,0);
    check(!mesh_source::unpackInfluences(packed,2,v), "accepted nonfinite influence");
    LLJoint root(0), joint(1), tip(2);
    root.addChild(&joint);
    joint.addChild(&tip);
    root.setScale(LLVector3(1.3f,.6f,1.1f));
    root.setPosition(LLVector3(.1f,.2f,3576.f));
    root.setRotation(LLQuaternion(.6f, LLVector3(0,0,1)));
    joint.setPosition(LLVector3(1,-.3f,.4f));
    joint.setRotation(LLQuaternion(-.4f, LLVector3(0,1,0)));
    tip.setPosition(LLVector3(.5f,.5f,-.2f));
    for (int pass=0; pass<3; ++pass)
    {
        if (pass==1) tip.setPosition(LLVector3(-.2f,.5f,.1f));
        LLMatrix4a observed;
        const auto updates = LLJoint::sNumUpdates;
        const auto dirty = tip.mDirtyFlags;
        check(mesh_source::jointWorld(&tip, observed), "missing pose");
        check(updates==LLJoint::sNumUpdates && tip.mDirtyFlags==dirty, "observer mutated a joint");
        const auto& actual = tip.getWorldMatrix4a();
        for (int i=0; i<16; ++i)
            check(std::abs(observed.getF32ptr()[i]-actual.getF32ptr()[i])<1.e-6f, "joint reconstruction");
    }
}

void append(Sample& frame, std::vector<MeshObject>& out, LLVolume& primitive, Word slot,
            const LLVector3& scale, const LLVector3& position, const Real4& colour, bool rigged=false)
{
    auto& object = frame.objects.emplace_back();
    object.key = {slot,1};
    object.flags = Enabled | BoundsUnknown;
    object.type = 89;
    if (rigged)
    {
        object.skeleton = {1,1};
        object.flags |= Rigged;
    }
    auto& mesh = out.emplace_back();
    mesh.key = object.key;
    mesh.parent = object.skeleton;
    LLMatrix4 shape, model;
    shape.initAll(scale, LLQuaternion::DEFAULT, LLVector3::zero);
    model.initAll(LLVector3(1,1,1), LLQuaternion(.27f, LLVector3(0,0,1)), position);
    const float bend = .27f*(static_cast<float>(frame.tick)-2.5f);
    LLMatrix4 moved = model;
    moved.mMatrix[3][0] += bend;
    for (S32 i=0; i<primitive.getNumVolumeFaces(); ++i)
    {
        auto& f = primitive.getVolumeFace(i);
        check(f.mNumVertices>2 && f.mNumVertices<=f.mNumAllocatedVertices && f.mNumIndices>0 &&
              f.mNumIndices%3==0 && f.mPositions && f.mNormals && f.mTexCoords && f.mIndices,
              "incomplete LLVolume face");
        auto& face = object.faces.emplace_back();
        face.family = 3;
        face.alpha = colour[3]<1.f ? 1u : 0u;
        face.flags = 2;
        face.base = colour;
        face.roughness = .6f;
        face.vertices = f.mNumVertices;
        face.indices = f.mNumIndices;
        auto& part = mesh.parts.emplace_back();
        part.face = static_cast<Word>(i);
        check(mesh_source::appendTransform(part.palette,LLMatrix4a(shape),LLMatrix4a(model)), "transform");
        if (rigged)
        {
            check(mesh_source::appendTransform(part.palette,LLMatrix4a(shape),LLMatrix4a(moved)), "skin");
            // Only the private primitive receives synthetic skin data.
            if (!f.mWeights) f.allocateWeights(f.mNumVertices);
            for (S32 j=0; j<f.mNumVertices; ++j)
            {
                const float w = .5f+.75f*f.mPositions[j].getF32ptr()[2];
                f.mWeights[j].set((1-w)*.5f,1.f+w*.5f,0,0);
            }
        }
        check(mesh_source::copyFace(f,rigged,part), "face copy");
        check(std::equal(part.indices.begin(),part.indices.end(),f.mIndices,f.mIndices+f.mNumIndices),
              "local triangle order");
        for (S32 j=0; j<f.mNumVertices; ++j)
        {
            const auto& v = part.vertices[j];
            const auto* p = f.mPositions[j].getF32ptr();
            const float w = rigged ? .5f+.75f*p[2] : 0.f;
            check(std::equal(v.position.begin(),v.position.end(),p) &&
                  std::equal(v.normal.begin(),v.normal.end(),f.mNormals[j].getF32ptr()) &&
                  std::equal(v.uv.begin(),v.uv.end(),f.mTexCoords[j].mV),"surface streams");
            check(std::abs(v.weights[1]-w)<1.e-6f && (!rigged || v.joints[1]==1), "joint weights");
            LLVector3 expected = (LLVector3(p[0],p[1],p[2])*shape)*model;
            expected.mV[0] += w*bend;
            for (int k=0; k<3; ++k)
            {
                double got = 0, sum = 0;
                for (int a=0; a<4; ++a)
                {
                    const auto& m = part.palette.at(v.joints[a]);
                    got += v.weights[a]*(m[k]*double(p[0])+m[4+k]*double(p[1])+m[8+k]*double(p[2])+m[12+k]);
                    sum += v.weights[a];
                }
                check(std::abs(got/sum-expected.mV[k])<(k==2?.00025:1.e-6), "local-to-agent palette");
            }
        }
    }
}

void emit(Word tick, LLVolume& box, LLVolume& tube)
{
    Sample frame;
    frame.tick=tick;
    frame.world=1;
    frame.width=640;
    frame.height=400;
    auto& camera=frame.views.emplace_back();
    camera.eye={0,-5,3577.25f};
    camera.at={0,.9701425f,-.2425356f};
    camera.left={-1,0,0};
    camera.up={0,.2425356f,.9701425f};
    camera.fov=.75f;
    camera.aspect=1.6f;
    camera.nearPlane=.05f;
    camera.farPlane=24;

    std::vector<MeshObject> meshes;
    auto& owner=frame.objects.emplace_back();
    owner.key={1,1};
    owner.flags=Avatar|Control|Enabled|BoundsUnknown;
    owner.type=16;
    auto& control=meshes.emplace_back();
    control.key=owner.key;
    control.kind=ControlGeometry;
    control.expected.push_back({2,1});
    append(frame,meshes,tube,2,LLVector3(1,1,1.7f),LLVector3(.9f,0,3576.f),{.13f,.64f,.65f,1},true);
    append(frame,meshes,box,3,LLVector3(1.3f,1.2f,1.2f),LLVector3(-.8f,0,3575.75f),{.82f,.24f,.08f,1});
    append(frame,meshes,box,4,LLVector3(5,4,.2f),LLVector3(0,0,3575.05f),{.2f,.22f,.3f,1});
    append(frame,meshes,box,5,LLVector3(2,.03f,.42f),LLVector3(-.5f,-1,3576.f),{.11f,.58f,.92f,.38f});
    auto& lamp=frame.objects.emplace_back();
    lamp.key={6,1};
    lamp.flags=Light|Eligible;
    lamp.trs.position={.4f,-1.f,3577.f};
    lamp.light.radius=4;
    lamp.light.color={1,.8f,.55f};

    const auto census=encode(std::move(frame),1);
    const auto name=std::to_string(tick);
    std::ofstream scene(name+".m1",std::ios::binary);
    scene.write(reinterpret_cast<const char*>(census.data()),census.size());
    scene.close();
    check(scene.good(),"scene write");
    std::ofstream geometry(name+".m1g",std::ios::binary);
    writeMeshes(geometry,tick,census,meshes);
    geometry.close();
    check(geometry.good(),"geometry write");
    MeshBudget budget;
    MeshStreams streams;
    for (auto& m:meshes)
        for (auto& part:m.parts)
        {
            const auto* source=&part;
            auto n=part.vertices.size(), ni=part.indices.size();
            const bool rigged=part.palette.size()>1;
            check(!streams.admit(budget,part,source,rigged,n,ni,[]{return true;}),"stream insertion");
            auto repeat=MeshPart{};
            repeat.palette=part.palette;
            check(!streams.admit(budget,repeat,source,rigged,n,ni,[]{return false;}) &&
                  repeat.shared==part.shared,"source identity cache");
        }
    check(meshes[2].parts[0].shared==meshes[3].parts[0].shared &&
          meshes[2].parts[0].shared==meshes[4].parts[0].shared,"inconsistent cube streams");
    auto collision=MeshPart{};
    const auto& original=meshes[2].parts.front();
    collision.palette=original.palette;
    collision.vertices=original.stream().vertices;
    collision.indices=original.stream().indices;
    collision.vertices[0].uv[0]+=.125f;
    check(!streams.admit(budget,collision,&collision,false,collision.vertices.size(),collision.indices.size(),
                         []{return true;}) && collision.shared!=original.shared,"false geometry merge");
    std::ofstream compact(name+".shared",std::ios::binary);
    writeMeshes(compact,tick,census,std::move(meshes));
    compact.close();
    check(compact.good(),"shared geometry write");
}
} // namespace

int main()
{
    try
    {
        testJoints();
        LLVolumeParams params;
        LLPointer<LLVolume> box = new LLVolume(params,3.f);
        check(box->getNumVolumeFaces()==6,"cube faces");
        params.setType(LL_PCODE_PROFILE_CIRCLE,LL_PCODE_PATH_LINE);
        params.setHollow(.6f);
        params.setTwistEnd(.32f);
        LLPointer<LLVolume> tube = new LLVolume(params,3.f);
        check(tube->getNumVolumeFaces()>=4,"tube faces");
        for (Word tick=1;tick<=4;++tick) emit(tick,*box,*tube);
        std::cout << "PASS LLVolume face streams, transforms, joint reconstruction and skin weights\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
