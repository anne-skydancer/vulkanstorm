// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "record_session.h"
#include "../llstartup.h"

namespace render_extract::records
{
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
