// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "llriggedrevision.h"
#include "../llshadowranges.h"
#include "llvertexbuffer.h"

namespace render_extract
{
// Only the isolated Windows prelogin harness requests a real strider upload.
// No texture, shader, avatar, scene, settings or saved profile is required.
inline void checkRiggedUpload()
{
#if LL_WINDOWS
    wchar_t flag[2]{};
    size_t length=0;
    if (_wgetenv_s(&length,flag,std::size(flag),L"VKSTORM_TEST_RIGGED_UPLOAD") ||
        length!=2 || *flag!=L'1') return;
    const auto probe=[] {
        using VB=LLVertexBuffer;
        LLPointer<VB> vb=new VB(VB::MAP_VERTEX|VB::MAP_NORMAL|VB::MAP_TEXCOORD0|VB::MAP_WEIGHT4);
        const auto token=[&] { return llriggedrevision::current(vb.get()); };
        if (!vb->allocateBuffer(8,6) || token()) return false;
        LLStrider<LLVector4a> p,w;
        LLStrider<U16> idx;
        for (U32 part=0; part<2; ++part)
        {
            if (!vb->getVertexStrider(p,4*part,4) || !vb->getWeight4Strider(w,4*part,4) ||
                !vb->getIndexStrider(idx,3*part,3)) return false;
            for (U32 v=0; v<4; ++v)
            {
                p[v].set(part ? 3.f : 0.f,F32(v)*.1f,0.f);
                w[v].set(.5f,0.f,0.f);
                if (v<3) idx[v]=U16(4*part+v);
            }
        }
        vb->unmapBuffer();
        const auto original=token();
        if (!original) return false;
        const float identity[]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        const llshadowranges::Face face(identity,identity);
        llshadowranges::Pool pool;
        pool.begin();
        const auto kept=[&] {
            U32 total=0;
            pool.select(token(),3,3,8,reinterpret_cast<const float*>(vb->getMappedData()),
                reinterpret_cast<const float*>(vb->getMappedData()+vb->getOffset(VB::TYPE_WEIGHT4)),
                reinterpret_cast<const U16*>(vb->getMappedIndices()),identity,1,face,
                [&](U32,U32 count) { total+=count; });
            return total;
        };
        if (kept() || kept() || pool.meter.hits!=1) return false;
        if (!vb->getVertexStrider(p,4,1) || token()) return false;
        p[0].set(0.f,0.f,0.f);
        vb->unmapBuffer();
        return token()>original && kept()==3 && !pool.meter.fallback;
    };
    if (probe()) LL_INFOS("ProjectorShadows") << "Rigged upload and revision probe passed" << LL_ENDL;
    else LL_WARNS("ProjectorShadows") << "Rigged upload and revision probe failed" << LL_ENDL;
#endif
}
}
