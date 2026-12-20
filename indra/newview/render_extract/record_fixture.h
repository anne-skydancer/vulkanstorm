// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "record_session.h"
#include "../llgltfmateriallist.h"
#include "../llstartup.h"

namespace render_extract::records
{
// Drive the actual texture-entry copy, material list and completion callbacks.
// Register both assets locally before assigning either ID. Never ask a simulator.
inline void materialProbe(LLVOVolume& object)
{
    struct Asset final : LLFetchedGLTFMaterial
    {
        using LLFetchedGLTFMaterial::materialBegin;
        using LLFetchedGLTFMaterial::materialComplete;
        size_t callbacks() const { return materialCompleteCallbacks.size(); }
    };
    if (object.getNumTEs()<3) return;
    const auto first=LLUUID::generateNewID(), second=LLUUID::generateNewID();
    LLPointer<Asset> a=new Asset(), b=new Asset();
    gGLTFMaterialList.addMaterial(first,a);
    gGLTFMaterialList.addMaterial(second,b);
    LLPointer<LLGLTFMaterial> overrides=new LLGLTFMaterial();
    overrides->mMetallicFactor=0.25f;
    overrides->mTextureTransform[0].mRotation=0.5f;
    const auto render=[&]() -> LLGLTFMaterial* {
        auto* face=object.getTE(0);
        return face->isGLTFRenderMaterialReady() ? face->getGLTFRenderMaterial() : nullptr;
    };
    object.setRenderMaterialID(1,first,false);
    object.setTEGLTFMaterialOverride(1,overrides);
    object.setRenderMaterialID(0,first,false);
    object.LLPrimitive::setTE(0,*object.getTE(1));
    const bool pending=!object.getTE(0)->isGLTFRenderMaterialReady();
    object.updateTEMaterialTextures(0);
    const bool copied=pending && object.getRenderMaterialID(1)==first && render() &&
        render()!=a.get() && render()!=object.getTE(1)->getGLTFRenderMaterial() &&
        render()->mMetallicFactor==0.25f && a->mMetallicFactor==1.f;

    b->materialBegin();
    object.setRenderMaterialID(0,second,false,false);
    const size_t queued=b->callbacks();
    const bool provisional=render() && render()!=b.get() && render()->mMetallicFactor==0.25f;
    for (int i=0;i<32;++i) object.updateTEMaterialTextures(0);
    const bool stable=queued>0 && b->callbacks()==queued;
    b->mRoughnessFactor=0.125f;
    b->materialComplete(true);
    const bool refreshed=render() && render()->mMetallicFactor==0.25f &&
        render()->mRoughnessFactor==0.125f && !b->callbacks();
    const auto* published=dynamic_cast<const LLFetchedGLTFMaterial*>(render());
    const bool isolated=published && published->isLoaded() && published->mTextureEntires.empty() &&
        !published->mBaseColorTexture && !published->mNormalTexture;

    a->materialBegin();
    object.setRenderMaterialID(0,first,false,false);
    object.setRenderMaterialID(0,second,false,false);
    LLPointer<LLGLTFMaterial> replacement=render();
    object.setRenderMaterialID(2,first,false,false);
    object.setNumTEs(2);
    a->materialComplete(true);
    const bool stale=replacement.notNull() && render()==replacement.get();

    object.setTEGLTFMaterialOverride(0,overrides);
    a->materialBegin();
    object.setRenderMaterialID(0,first,false,false);
    object.setRenderMaterialID(0,LLUUID::null,false,false);
    a->materialComplete(false);
    object.updateTEMaterialTextures(0);
    auto* uv=object.getTE(0)->getGLTFMaterialOverride();
    const bool removed=object.getTE(0)->isGLTFRenderMaterialReady() && !render() &&
        uv && uv!=overrides.get() && uv->isClearedForBaseMaterial() &&
        uv->mTextureTransform[0].mRotation==0.5f && overrides->mMetallicFactor==0.25f;
    object.LLPrimitive::setTE(0,*object.getTE(1));
    object.updateTEMaterialTextures(0);
    const bool detached=object.getTE(0)->isGLTFRenderMaterialReady() && !render();
    object.setRenderMaterialID(0,second,false,false);
    object.setTEGLTFMaterialOverride(0,overrides);
    const bool replay=render() && render()->mMetallicFactor==0.25f && render()->mRoughnessFactor==0.125f;
    a->materialBegin();
    object.setRenderMaterialID(0,first,false,false);
    object.setTEGLTFMaterialOverride(0,nullptr);
    a->materialComplete(true);
    const bool cleared=render()==a.get() && !object.getTE(0)->getGLTFMaterialOverride();
    // The old ID of face 2 is still present in the parameter block. Regrowing
    // from face 1 must publish a new copy even if that ID has not changed.
    object.setNumTEs(4);
    auto* src=object.getTE(1);
    bool grown=object.getNumTEs()==4;
    for (U8 i=2;i<object.getNumTEs();++i)
    {
        auto* face=object.getTE(i);
        auto* copy=face->isGLTFRenderMaterialReady() ? face->getGLTFRenderMaterial() : nullptr;
        grown= grown && object.getRenderMaterialID(i)==first && copy && copy->mMetallicFactor==0.25f &&
            copy!=src->getGLTFRenderMaterial() && face->getGLTFMaterialOverride()!=src->getGLTFMaterialOverride();
    }
    object.setRenderMaterialID(-1,LLUUID::null,false,false);
    gGLTFMaterialList.removeMaterial(first);
    gGLTFMaterialList.removeMaterial(second);
    LL_INFOS("Window") << "M5 material fixture copied=" << copied << " provisional=" << provisional
        << " stable=" << stable << " refreshed=" << refreshed << " stale=" << stale
        << " removed=" << removed << " detached=" << detached << " replay=" << replay
        << " isolated=" << isolated << " cleared=" << cleared << " grown=" << grown << LL_ENDL;
}

// Explicit signed-out harness. No simulator, GPU draw or saved scene.
// Exercise the real list, volume, drawable and TE setters in process.
inline void signedOutProbe()
{
    static thread_local bool checked=false;
    if (checked || LLStartUp::getStartupState()!=STATE_LOGIN_WAIT) return;
    checked=true;
    char flag[2]{};
    if (GetEnvironmentVariableA("VKSTORM_TEST_RECORDS",flag,sizeof(flag))!=1 || flag[0]!='1') return;
    if (!session || gObjectList.getNumObjects()!=0)
    {
        LL_WARNS("Window") << "M5 record fixture requires empty login scene" << LL_ENDL;
        return;
    }
    LL_INFOS("Window") << "M5 record fixture begin" << LL_ENDL;
    LLViewerRegion region(0,LLHost{},256,16,256.f);
    auto* a=volume(gObjectList.createObjectViewer(LL_PCODE_VOLUME,&region));
    auto* b=volume(gObjectList.createObjectViewer(LL_PCODE_VOLUME,&region));
    Serial serial=0;
    // The local region contributes terrain patches to the same object
    // list. Let the bounded sweep reach the two volumes before editing.
    const auto sweep=[&] {
        const auto before=session->completedSweeps();
        for (int i=0;i<32 && session->completedSweeps()==before;++i) advance(++serial,0);
    };
    if (a && b)
    {
        a->setVolume(LLVolumeParams{},0);
        a->mDrawable=new LLDrawable(a,true);
        a->mDrawable->setSpatialExtents(LLVector3(-1,-1,-1),LLVector3(1,1,1));
        for (int i=0;i<a->getNumTEs();++i)
            a->mDrawable->addFace(static_cast<LLFacePool*>(nullptr),nullptr)->setTEOffset(i);
        b->setNumTEs(1);
        sweep();
        a->setTEGlow(1,0.25f);
        a->setTEColor(0,LLColor4(0.75f,0.125f,0.5f,1.f));
        b->setTEOffset(0,0.5f,0.125f);
        b->setPosition(LLVector3(1,2,3),false);
        sweep();
        session->report("edited");
        b->setVolume(LLVolumeParams{},0);
        sweep();
        session->report("joined");
        if (a->getVolume() && a->getVolume()==b->getVolume())
        {
            a->getVolume()->genTangents(0);
            a->getVolume()->genTangents(0);
        }
        sweep();
        session->report("shared");
        // Bypass the viewer setter once. This change must be named and
        // rejected without mutating the stored record to make it agree.
        if (a->getNumTEs()>1) a->getTE(1)->setGlow(0.75f);
        sweep();
        session->report("negative");
        a->setTEGlow(1,0.5f);
        sweep();
        materialProbe(*b);
    }
    if (a) gObjectList.killObject(a);
    if (b) gObjectList.killObject(b);
    gObjectList.cleanDeadObjects(false);
    advance(serial+1,serial);
    advance(serial+2,serial+1);
    stop();
    LL_INFOS("Window") << "M5 record fixture end" << LL_ENDL;
    start();
}
}
