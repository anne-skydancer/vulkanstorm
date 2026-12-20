// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "record_session.h"
#include "record_pose_probe.h"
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

// Only the writer resolves the shared base. The other volume observes
// it twice, including through a face with its own private render copy.
template<class Sweep>
inline void bindingProbe(LLVOVolume& reader,LLVOVolume& writer,const Sweep& sweep)
{
    if (reader.getNumTEs()<3 || writer.getNumTEs()<2 || !LLViewerFetchedTexture::sWhiteImagep) return;
    const auto id=LLUUID::generateNewID();
    LLPointer<LLFetchedGLTFMaterial> base=new LLFetchedGLTFMaterial();
    gGLTFMaterialList.addMaterial(id,base);
    reader.setRenderMaterialID(1,id,false,false);
    reader.setRenderMaterialID(2,id,false,false);
    LLPointer<LLGLTFMaterial> overrides=new LLGLTFMaterial();
    overrides->mMetallicFactor=0.25f;
    reader.setTEGLTFMaterialOverride(1,overrides);
    writer.setRenderMaterialID(1,id,false,false);
    writer.setTEGLTFMaterialOverride(1,nullptr);
    // Seed an existing binding with a null logical texture ID. The real
    // publisher will clear it without making a network request.
    base->mNormalTexture=LLViewerFetchedTexture::sWhiteImagep;
    sweep();
    session->report("bound");
    const auto before=snapshot(reader);
    writer.updateTEMaterialTextures(1);
    const auto after=snapshot(reader);
    const auto stale=difference(before,after);
    const auto& old=before.appearance->looks[1];
    const auto& now=after.appearance->looks[1];
    const bool isolated=old && now && old->render && now->render &&
        old->render->metallic==0.25f && now->render->metallic==0.25f &&
        old->render->resolved==now->render->resolved && !base->mNormalTexture;
    LL_INFOS("Window") << "M5 binding fixture stale=" << (stale.field ? stale.field : "none")
        << " face=" << stale.face << " isolated=" << isolated << LL_ENDL;
    sweep();
    session->report("resolved");
    for (int i=0;i<32;++i) writer.updateTEMaterialTextures(1);
    sweep();
    session->report("repeated");
    gGLTFMaterialList.removeMaterial(id);
}

// Explicit signed-out harness. No simulator, GPU draw or saved scene.
// Exercise the real list, volume, drawable and TE setters in process.
template<class SunFixture>
inline bool signedOutProbe(SunFixture&& sun)
{
    static thread_local bool checked=false;
    if (checked || LLStartUp::getStartupState()!=STATE_LOGIN_WAIT) return false;
    checked=true;
    char flag[2]{};
    if (GetEnvironmentVariableA("VKSTORM_TEST_RECORDS",flag,sizeof(flag))!=1 || flag[0]!='1') return false;
    if (!session || gObjectList.getNumObjects()!=0)
    {
        LL_WARNS("Window") << "M5 record fixture requires empty login scene" << LL_ENDL;
        return false;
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
        LL_INFOS("Window") << "M5 pose fixture classified=" << poseProbe() << LL_ENDL;
        a->setVolume(LLVolumeParams{},0);
        a->mDrawable=new LLDrawable(a,true);
        a->mDrawable->setSpatialExtents(LLVector3(-1,-1,-1),LLVector3(1,1,1));
        for (int i=0;i<a->getNumTEs();++i)
            a->mDrawable->addFace(static_cast<LLFacePool*>(nullptr),nullptr)->setTEOffset(i);
        a->mDrawable->setState(LLDrawable::BUILT);
        a->updateRelativeXform();
        auto* partition=region.getSpatialPartition(LLViewerRegion::PARTITION_VOLUME);
        auto* group=partition ? partition->put(a->mDrawable.get(),false) : nullptr;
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
        session->report("restored");
        b->setPosition(LLVector3(8,3,4),false);
        const bool current=session->pendingMove(serial+1,*b);
        sweep();
        session->report("moved");
        b->setTEGlow(0,0.125f);
        sweep();
        session->report("tinted");
        note(b,Event::skin);
        sweep();
        session->report("skin");
        note(b,Event::rebuild);
        sweep();
        session->report("coarse");
        b->setTESelected(1,true);
        sweep();
        session->report("selected");
        b->setTESelected(1,false);
        sweep();
        session->report("deselected");
        // Simulate a neighboring drawable initiating a face rebuild.
        a->mDrawable->getFaces()[1]->setState(LLFace::FULLBRIGHT);
        note(a,Event::faces);
        sweep();
        session->report("neighbor");
        sun(*a);
        // Keep an independent pre-change snapshot. The old notification
        // gap must reproduce the exact field and face seen in the world.
        // Exercise real non-playing media without a URL, plugin or fetch.
        if (a->mDrawable->getFaces().size()>4)
        {
            auto* face=a->mDrawable->getFaces()[4];
            auto* other=a->mDrawable->getFaces()[3];
            auto* normal=a->mDrawable->getFaces()[2];
            auto texture=LLViewerTextureManager::getLocalTexture(false,false);
            LLPointer<LLViewerMediaTexture> media=LLViewerTextureManager::getMediaTexture(LLUUID::generateNewID(),false);
            face->setDiffuseMap(texture.get());
            other->setDiffuseMap(texture.get());
            normal->setNormalMap(texture.get());
            const auto prior=snapshot(*a);
            media->addMediaToFace(face);
            media->addMediaToFace(face);
            const auto stale=difference(prior,snapshot(*a));
            LL_INFOS("Window") << "M5 media fixture stale=" << (stale.field ? stale.field : "none")
                << " face=" << stale.face << LL_ENDL;
            sweep();
            session->report("direct");
            media->removeMediaFromFace(face);
            sweep();
            session->report("cleared");
            // Two diffuse subscribers on the same object, one normal map.
            texture->setParcelMedia(media.get());
            texture->setParcelMedia(media.get());
            sweep();
            session->report("parcel");
            media->addMediaToFace(face);
            media->removeMediaFromFace(face);
            sweep();
            session->report("masked");
            other->setDiffuseMap(nullptr);
            sweep();
            session->report("unbound");
            // The spare slot after removal must not be notified.
            texture->setParcelMedia(nullptr);
            sweep();
            session->report("detached");
            texture->setParcelMedia(media.get());
            sweep();
            session->report("reattached");
            other->setDiffuseMap(texture.get());
            sweep();
            session->report("rebound");
            texture->setParcelMedia(nullptr);
            face->setDiffuseMap(nullptr);
            other->setDiffuseMap(nullptr);
            normal->setNormalMap(nullptr);
            sweep();
            session->report("unshared");
            // A service reply can clear the TE flag before a drawable exists.
            // The final value equals the original, so read once, write nothing.
            b->getTE(0)->setMediaFlags(LLTextureEntry::MF_HAS_MEDIA);
            b->syncMediaData(0,LLSD(),false,true);
            sweep();
            session->report("synchronized");
        }
        // A parent can move without changing a child's local transform.
        // Reconstruct from the dirty chain without writing the live pose.
        LLJoint root(0), joint(1);
        root.addChild(&joint);
        root.setPosition(LLVector3(2,3,3576));
        joint.setPosition(LLVector3(1,0,0));
        LLMatrix4a first,second;
        const bool before=mesh_source::jointWorld(&joint,first);
        root.setPosition(LLVector3(3,3,3576));
        const auto updates=LLJoint::sNumUpdates;
        const auto dirty=joint.mDirtyFlags;
        const bool posed=before && mesh_source::jointWorld(&joint,second) &&
            updates==LLJoint::sNumUpdates && dirty==joint.mDirtyFlags &&
            first.getF32ptr()[12]==3.f && second.getF32ptr()[12]==4.f &&
            std::equal(second.getF32ptr(),second.getF32ptr()+16,joint.getWorldMatrix4a().getF32ptr());
        const bool sealed=group && session->publicationProbe(serial+1,*a);
        LL_INFOS("Window") << "M5 current fixture pending=" << current << " pose=" << posed
            << " sealed=" << sealed << " grouped=" << bool(group) << LL_ENDL;
        if (group) partition->remove(a->mDrawable.get(),group);
        materialProbe(*b);
        bindingProbe(*a,*b,sweep);
    }
    if (a) gObjectList.killObject(a);
    if (b) gObjectList.killObject(b);
    gObjectList.cleanDeadObjects(false);
    advance(serial+1,serial);
    advance(serial+2,serial+1);
    stop();
    LL_INFOS("Window") << "M5 record fixture end" << LL_ENDL;
    start();
    return true;
}

// Explicit signed-out fixture only. Verify the actual GL copy even when
// Windows Graphics Capture cannot obtain a composited client. No pixels
// leave this function. Do not change any pack parameters or PBO bindings.
inline void presentationProbe(int width,int height)
{
    if (LLStartUp::getStartupState()!=STATE_LOGIN_WAIT || !glReadnPixels ||
        width<=0 || height<=0 || width>8192 || height>8192) return;
    for (GLenum key:{GL_PIXEL_PACK_BUFFER_BINDING,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_ROWS,GL_PACK_SKIP_PIXELS})
    {
        GLint value{};
        glGetIntegerv(key,&value);
        if (value) return;
    }
    GLint alignment{},source{},read{};
    glGetIntegerv(GL_PACK_ALIGNMENT,&alignment);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&source);
    glGetIntegerv(GL_READ_BUFFER,&read);
    if (!source || read!=GL_COLOR_ATTACHMENT0 || (width*4)%alignment) return;
    const GLsizei size=width*height*4;
    std::vector<U8> target(size),back(size);
    glReadnPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,size,target.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
    GLint prior{};
    glGetIntegerv(GL_READ_BUFFER,&prior);
    glReadBuffer(GL_BACK);
    glReadnPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,size,back.data());
    glReadBuffer(prior);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,source);
    std::array<bool,4096> bins{};
    U32 differences{};
    for (GLsizei i=0;i<size;i+=4)
    {
        bins[((target[i]>>4)<<8) | ((target[i+1]>>4)<<4) | (target[i+2]>>4)]=true;
        differences+=!std::equal(target.data()+i,target.data()+i+3,back.data()+i);
    }
    LL_INFOS("Window") << "M5 signed-out copy pixels=" << size/4
        << " colors=" << std::count(bins.begin(),bins.end(),true)
        << " changed=" << differences << LL_ENDL;
}
}
