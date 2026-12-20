// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../lldrawable.h"
#include "../llviewerdisplay.h"
#include "../llviewerobjectlist.h"
#include "../llviewerregion.h"
#include "../llviewertexture.h"
#include "../llvoavatar.h"
#include "llmodel.h"
#include "llvolumemgr.h"
#include "record_events.h"
#include "record_look.h"
#include "../../../experiments/llrender/core/record_journal.h"

namespace render_extract::records
{
using namespace render::records;

// This stage validates the CPU inputs to the mesh store. It doesn't copy
// vertex buffers, bake transforms or retain a pointer into the viewer.
struct Surface
{
    S32 vertices{}, indices{};
    U32 type{};
    bool positions{}, normals{}, uv{}, weights{}, tangents{}, indexed{};
    bool operator==(const Surface&) const = default;
};

struct Row
{
    Id region{}, parent{}, actor{}, mesh{}, skin{};
    U32 local{};
    U64 skinHash{};
    bool hasSkin{}, assetLoaded{};
    std::array<float,16> bindShape{};
    U8 attachment{}, profile{}, path{}, sculptType{};
    bool hud{}, orphan{}, drawable{}, built{}, active{}, root{}, hidden{}, forced{}, rigged{}, bounded{};
    S32 requested{-1}, resident{-1}, sculptLevel{-1}, drawableFaces{};
    std::array<float,3> position{}, scale{};
    std::array<float,4> rotation{};
    std::array<float,6> bounds{};
    std::array<float,16> relative{};
    std::array<float,9> inverseTranspose{};
    std::array<float,17> shape{};
    std::vector<Surface> surfaces;
    std::vector<std::optional<Look>> looks;
};

struct Difference
{
    const char* field{};
    int face{-1};
};

inline Difference difference(const Row& a,const Row& b)
{
#define RECORD_FIELD(member) if (!look_detail::same(a.member,b.member)) return {#member}
    RECORD_FIELD(region);
    RECORD_FIELD(local);
    RECORD_FIELD(parent);
    RECORD_FIELD(actor);
    RECORD_FIELD(attachment);
    RECORD_FIELD(hud);
    RECORD_FIELD(orphan);
    RECORD_FIELD(drawable);
    RECORD_FIELD(built);
    RECORD_FIELD(active);
    RECORD_FIELD(root);
    RECORD_FIELD(hidden);
    RECORD_FIELD(forced);
    RECORD_FIELD(rigged);
    RECORD_FIELD(position);
    RECORD_FIELD(rotation);
    RECORD_FIELD(scale);
    RECORD_FIELD(relative);
    RECORD_FIELD(inverseTranspose);
    RECORD_FIELD(bounded);
    RECORD_FIELD(bounds);
    RECORD_FIELD(requested);
    RECORD_FIELD(resident);
    RECORD_FIELD(mesh);
    RECORD_FIELD(assetLoaded);
    RECORD_FIELD(profile);
    RECORD_FIELD(path);
    RECORD_FIELD(sculptType);
    RECORD_FIELD(sculptLevel);
    RECORD_FIELD(shape);
    RECORD_FIELD(skin);
    RECORD_FIELD(skinHash);
    RECORD_FIELD(hasSkin);
    RECORD_FIELD(bindShape);
    RECORD_FIELD(drawableFaces);
#undef RECORD_FIELD
    if (a.surfaces.size()!=b.surfaces.size()) return {"mesh.faces"};
    for (std::size_t i=0;i<a.surfaces.size();++i)
    {
#define SURFACE_FIELD(member) if (a.surfaces[i].member!=b.surfaces[i].member) return {"mesh." #member,int(i)}
        SURFACE_FIELD(vertices);
        SURFACE_FIELD(indices);
        SURFACE_FIELD(type);
        SURFACE_FIELD(positions);
        SURFACE_FIELD(normals);
        SURFACE_FIELD(uv);
        SURFACE_FIELD(weights);
        SURFACE_FIELD(tangents);
        SURFACE_FIELD(indexed);
#undef SURFACE_FIELD
    }
    if (a.looks.size()!=b.looks.size()) return {"look.count"};
    for (std::size_t i=0;i<a.looks.size();++i)
    {
        if (bool(a.looks[i])!=bool(b.looks[i])) return {"look.entry",int(i)};
        if (a.looks[i])
            if (const char* field=difference(*a.looks[i],*b.looks[i])) return {field,int(i)};
    }
    return {};
}

inline bool sameRow(const Row& a,const Row& b) { return !difference(a,b).field; }

inline LLVOVolume* volume(LLViewerObject* object)
{
    if (!object || object->isDead() || object->getPCode()!=LL_PCODE_VOLUME) return nullptr;
    return static_cast<LLVOVolume*>(object);
}

inline LLVOVolume* resolve(const Id& id)
{
    LLUUID uuid;
    std::copy(id.begin(),id.end(),uuid.mData);
    return volume(gObjectList.findObject(uuid));
}

inline Row snapshot(LLVOVolume& object)
{
    Row row;
    row.local=object.getLocalID();
    if (auto* region=object.getRegion()) row.region=look_detail::id(region->getRegionID());
    if (auto* parent=static_cast<LLViewerObject*>(object.getParent())) row.parent=look_detail::id(parent->getID());
    if (auto* actor=object.getAvatar()) row.actor=look_detail::id(actor->getID());
    row.attachment=object.getAttachmentState();
    row.hud=object.isHUDAttachment();
    row.orphan=object.isOrphaned();
    std::copy_n(object.getPosition().mV,3,row.position.begin());
    std::copy_n(object.getScale().mV,3,row.scale.begin());
    std::copy_n(object.getRotation().mQ,4,row.rotation.begin());
    for (int i=0;i<4;++i)
        std::copy_n(object.getRelativeXform().mMatrix[i],4,row.relative.begin()+4*i);
    for (int i=0;i<3;++i)
        std::copy_n(object.getRelativeXformInvTrans().mMatrix[i],3,row.inverseTranspose.begin()+3*i);

    auto* drawable=object.mDrawable.get();
    if (drawable && drawable->isDead()) drawable=nullptr;
    if (drawable)
    {
        row.drawable=true;
        row.built=!drawable->isNew();
        row.active=drawable->isActive();
        row.root=drawable->isRoot();
        // isVisible() would mutate visibility on a group hit.
        row.hidden=drawable->isState(LLDrawable::INVISIBLE);
        row.forced=drawable->isState(LLDrawable::FORCE_INVISIBLE);
        row.rigged=drawable->isState(LLDrawable::RIGGED);
        row.drawableFaces=drawable->getNumFaces();
        if (drawable->getEntry())
        {
            row.bounded=true;
            const auto* extents=drawable->getSpatialExtents();
            for (int i=0;i<2;++i)
                std::copy_n(extents[i].getF32ptr(),3,row.bounds.begin()+3*i);
        }
    }

    row.requested=object.getLOD();
    if (const auto* mesh=object.getVolume())
    {
        row.resident=LLVolumeLODGroup::getVolumeDetailFromScale(mesh->getDetail());
        row.assetLoaded=mesh->isMeshAssetLoaded();
        row.sculptLevel=mesh->getSculptLevel();
        row.profile=mesh->getProfileType();
        row.path=mesh->getPathType();
        const auto& p=mesh->getParams();
        row.mesh=look_detail::id(p.getSculptID());
        row.sculptType=p.getSculptType();
        row.shape={p.getBeginS(),p.getBeginT(),p.getEndS(),p.getEndT(),p.getHollow(),
                   p.getTwist(),p.getTwistBegin(),p.getRatioX(),p.getRatioY(),p.getShearX(),
                   p.getShearY(),p.getRadiusOffset(),p.getTaperX(),p.getTaperY(),
                   p.getRevolutions(),p.getSkew(),mesh->getDetail()};
        row.surfaces.reserve(mesh->getNumVolumeFaces());
        for (int i=0;i<mesh->getNumVolumeFaces();++i)
        {
            const auto& f=mesh->getVolumeFace(i);
            row.surfaces.push_back({f.mNumVertices,f.mNumIndices,f.mTypeMask,
                !!f.mPositions,!!f.mNormals,!!f.mTexCoords,!!f.mWeights,!!f.mTangents,!!f.mIndices});
        }
    }
    if (const auto* skin=object.getSkinInfo())
    {
        row.skin=look_detail::id(skin->mMeshID);
        row.skinHash=skin->mHash;
        // mHash omits the bind-shape matrix used for both positions and normals.
        row.hasSkin=true;
        std::copy_n(skin->mBindShapeMatrix.getF32ptr(),16,row.bindShape.begin());
    }
    row.looks.resize(object.getNumTEs());
    for (int i=0;i<object.getNumTEs();++i)
    {
        const auto* te=object.getTE(U8(i));
        const auto* face=i<row.drawableFaces ? drawable->getFaces()[i] : nullptr;
        if (te) row.looks[i]=look(*te,face,&object,i);
    }
    return row;
}
}
