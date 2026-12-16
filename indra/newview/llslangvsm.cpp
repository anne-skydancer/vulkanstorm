// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

#include "llviewerprecompiledheaders.h"

#include "llslangvsm.h"
#include "llvsmpose.h"

#include "llapp.h"
#include "llcharacter.h"
#include "llcontrolavatar.h"
#include "lldir.h"
#include "lldrawable.h"
#include "llfile.h"
#include "llglslshader.h"
#include "lllocalshadows.h"
#include "llrender.h"
#include "llrendertarget.h"
#include "llshadowdirtyfeed.h"
#include "lltimer.h"
#include "llviewercamera.h"
#include "llviewercontrol.h"
#include "llvoavatar.h"
#include "llvovolume.h"
#include "pipeline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

extern bool gCubeSnapshot; // reflection probe render (pipeline.cpp)

namespace
{

bool read_vsm_shader_file(const std::string& filename, std::string& out)
{
    const std::string path = gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "shaders", "slang_gen", filename);
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in.is_open())
    {
        LL_WARNS("Shader") << "LLVirtualShadowMaps: unable to open " << path << LL_ENDL;
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return !out.empty();
}

GLuint compile_vsm_compute(const std::string& filename)
{
    std::string src;
    if (!read_vsm_shader_file(filename, src))
    {
        return 0;
    }
    GLuint sh = glCreateShader(GL_COMPUTE_SHADER);
    const char* ptr = src.c_str();
    const GLint len = static_cast<GLint>(src.size());
    glShaderSource(sh, 1, &ptr, &len);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        GLint log_len = 0;
        glGetShaderiv(sh, GL_INFO_LOG_LENGTH, &log_len);
        std::string log(static_cast<size_t>(llmax(log_len, 1)), '\0');
        glGetShaderInfoLog(sh, log_len, nullptr, log.data());
        LL_WARNS("Shader") << "LLVirtualShadowMaps: compile failed for " << filename << ":\n" << log << LL_ENDL;
        glDeleteShader(sh);
        return 0;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, sh);
    glLinkProgram(prog);
    glDeleteShader(sh);

    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked)
    {
        GLint log_len = 0;
        glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &log_len);
        std::string log(static_cast<size_t>(llmax(log_len, 1)), '\0');
        glGetProgramInfoLog(prog, log_len, nullptr, log.data());
        LL_WARNS("Shader") << "LLVirtualShadowMaps: link failed for " << filename << ":\n" << log << LL_ENDL;
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

// World-aligned 6-face cubemap basis matching point_light.slang pickCubeFace()
// Face 0 (-Z), Face 1 (+X), Face 2 (-X), Face 3 (+Y), Face 4 (-Y), Face 5 (+Z)
void vsm_cube_basis(U32 face, LLVector3& right, LLVector3& up, LLVector3& look)
{
    switch (face)
    {
    case 1:  right.set(0.f, 0.f, 1.f);  up.set(0.f, 1.f, 0.f);  look.set(1.f, 0.f, 0.f);  break;
    case 2:  right.set(0.f, 0.f, -1.f); up.set(0.f, 1.f, 0.f);  look.set(-1.f, 0.f, 0.f); break;
    case 3:  right.set(1.f, 0.f, 0.f);  up.set(0.f, 0.f, 1.f);  look.set(0.f, 1.f, 0.f);  break;
    case 4:  right.set(1.f, 0.f, 0.f);  up.set(0.f, 0.f, -1.f); look.set(0.f, -1.f, 0.f); break;
    case 5:  right.set(-1.f, 0.f, 0.f); up.set(0.f, 1.f, 0.f);  look.set(0.f, 0.f, 1.f);  break;
    default: right.set(1.f, 0.f, 0.f);  up.set(0.f, 1.f, 0.f);  look.set(0.f, 0.f, -1.f); break;
    }
}

void build_face_view(const LLVector3& origin, U32 face, glm::mat4& view)
{
    LLVector3 r, u, look;
    vsm_cube_basis(face, r, u, look);
    const glm::vec3 eye(origin.mV[VX], origin.mV[VY], origin.mV[VZ]);
    const glm::vec3 rv(r.mV[VX], r.mV[VY], r.mV[VZ]);
    const glm::vec3 uv(u.mV[VX], u.mV[VY], u.mV[VZ]);
    const glm::vec3 zv(-look.mV[VX], -look.mV[VY], -look.mV[VZ]); // OpenGL +Z = -look

    view = glm::mat4(1.0f);
    view[0][0] = rv.x; view[1][0] = rv.y; view[2][0] = rv.z; view[3][0] = -glm::dot(rv, eye);
    view[0][1] = uv.x; view[1][1] = uv.y; view[2][1] = uv.z; view[3][1] = -glm::dot(uv, eye);
    view[0][2] = zv.x; view[1][2] = zv.y; view[2][2] = zv.z; view[3][2] = -glm::dot(zv, eye);
}

bool eligible_vsm_point_light(LLDrawable* drawable)
{
    if (!drawable || drawable->isDead())
    {
        return false;
    }
    LLVOVolume* volume = drawable->getVOVolume();
    if (!volume || volume->isDead() || volume->isLightSpotlight())
    {
        return false;
    }
    if (volume->getLightRadius() < 0.75f || volume->getLightLinearColor().magVecSquared() < 4.0e-4f)
    {
        return false;
    }
    if (volume->isAttachment() || volume->isHUDAttachment() || volume->getAvatar() != nullptr)
    {
        return false;
    }
    return true;
}

// Distance-adaptive virtual cube-face resolution with wide hysteresis bands:
// - Near lights (<= 14.5 m, retained out to 17.5 m): 8x8 pages = 1024x1024 per cube face
// - Mid lights  (14.5..29 m):                        4x4 pages =  512x512  per cube face
// - Far lights  (>= 29 m, retained in to 25 m):      2x2 pages =  256x256  per cube face
U32 choose_pages_per_axis(F32 dist_sq, F32 rad, U32 prev_axis)
{
    const F32 dist = std::sqrt(llmax(dist_sq, 0.f));
    const F32 eff_dist = llmax(0.f, dist - llmin(rad * 0.35f, 3.0f));
    const bool large_enough = rad >= 1.2f;
    if (prev_axis == 8u)
    {
        if (eff_dist <= (large_enough ? 17.5f : 8.0f))
        {
            return 8u;
        }
    }
    else if (eff_dist <= (large_enough ? 14.5f : 6.5f))
    {
        return 8u;
    }

    if (prev_axis == 2u)
    {
        if (eff_dist >= 25.0f)
        {
            return 2u;
        }
    }
    else if (eff_dist >= 29.0f)
    {
        return 2u;
    }
    return 4u;
}

} // namespace

void vkstorm::slang::waitForLightingSlot(GLsync& fence)
{
    if (!fence) return;
    GLenum status = glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ULL);
    while (status == GL_TIMEOUT_EXPIRED)
    {
        status = glClientWaitSync(fence, 0, 1000000000ULL);
    }
    if (status == GL_WAIT_FAILED)
    {
        LL_WARNS_ONCE("Shader") << "Lighting fence failed, draining outstanding commands" << LL_ENDL;
        glFinish();
    }
    glDeleteSync(fence);
    fence = nullptr;
}

LLVirtualShadowMaps::~LLVirtualShadowMaps()
{
    release();
}

bool LLVirtualShadowMaps::active() const
{
    return mReady
        && LLPipeline::RenderShadowMethod == LLShadowMethod::STOCHASTIC
        && LLPipeline::RenderShadowDetail > 1;
}

bool LLVirtualShadowMaps::init()
{
    if (mReady)
    {
        return true;
    }
    if (mAttempted)
    {
        return false;
    }
    mAttempted = true;

    // Test GL version only (on Linux GL 4.6 symbols are linked directly; null-checking triggers -Werror=address).
    if (gGLManager.mGLVersion < 4.59f)
    {
        LL_INFOS("Shader") << "LLVirtualShadowMaps: requires OpenGL 4.6 Core; disabled." << LL_ENDL;
        return false;
    }

    mMarkProg = compile_vsm_compute("vsmMarkPagesC.glsl");
    if (!mMarkProg)
    {
        return false;
    }

    // Allocate 8192x8192 D32F physical page pool (64x64 = 4096 pages of 128x128)
    glGenTextures(1, &mAtlasTex);
    glBindTexture(GL_TEXTURE_2D, mAtlasTex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F,
                   vkstorm::slang::kVsmPoolResolution, vkstorm::slang::kVsmPoolResolution);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glBindTexture(GL_TEXTURE_2D, 0);

    const U32 saved_fbo = LLRenderTarget::sCurFBO;
    glGenFramebuffers(1, &mFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, mAtlasTex, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, saved_fbo);
    if (status != GL_FRAMEBUFFER_COMPLETE)
    {
        LL_WARNS("Shader") << "LLVirtualShadowMaps: physical page pool FBO incomplete (0x"
                           << std::hex << status << std::dec << ")." << LL_ENDL;
        release();
        return false;
    }

    GLint ssbo_align = 256;
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &ssbo_align);
    const GLsizeiptr align = static_cast<GLsizeiptr>(llmax(ssbo_align, 256));
    auto align_up = [](GLsizeiptr v, GLsizeiptr a) -> GLsizeiptr { return (v + a - 1) & ~(a - 1); };

    mLightMetaStride = align_up(static_cast<GLsizeiptr>(sizeof(vkstorm::slang::VsmLightMeta) * vkstorm::slang::kVsmMaxViews), align);
    mPageTableStride = align_up(static_cast<GLsizeiptr>(sizeof(U32) * vkstorm::slang::kVsmMaxVirtualPages), align);
    mReadbackStride  = align_up(static_cast<GLsizeiptr>(sizeof(U32) * vkstorm::slang::kVsmMaxVirtualPages), align);

    constexpr GLbitfield kWritePersist = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    constexpr GLbitfield kReadPersist  = GL_MAP_READ_BIT  | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;

    glGenBuffers(1, &mLightMetaSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, mLightMetaSSBO);
    glBufferStorage(GL_SHADER_STORAGE_BUFFER, mLightMetaStride * kRingFrames, nullptr, kWritePersist);
    mLightMetaMapped = static_cast<U8*>(glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, mLightMetaStride * kRingFrames, kWritePersist));

    glGenBuffers(1, &mPageTableSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, mPageTableSSBO);
    glBufferStorage(GL_SHADER_STORAGE_BUFFER, mPageTableStride * kRingFrames, nullptr, kWritePersist);
    mPageTableMapped = static_cast<U8*>(glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, mPageTableStride * kRingFrames, kWritePersist));

    glGenBuffers(1, &mPageReqSSBO);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, mPageReqSSBO);
    glBufferStorage(GL_SHADER_STORAGE_BUFFER, static_cast<GLsizeiptr>(sizeof(U32) * vkstorm::slang::kVsmMaxVirtualPages), nullptr, 0);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    glGenBuffers(1, &mReadbackBuf);
    glBindBuffer(GL_COPY_WRITE_BUFFER, mReadbackBuf);
    glBufferStorage(GL_COPY_WRITE_BUFFER, mReadbackStride * kReadbackFrames, nullptr, kReadPersist);
    mReadbackMapped = static_cast<U8*>(glMapBufferRange(GL_COPY_WRITE_BUFFER, 0, mReadbackStride * kReadbackFrames, kReadPersist));
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);

    if (!mLightMetaMapped || !mPageTableMapped || !mReadbackMapped)
    {
        LL_WARNS("Shader") << "LLVirtualShadowMaps: persistent SSBO mapping failed." << LL_ENDL;
        release();
        return false;
    }

    mPhysPages.assign(kScenePages, PhysicalPage{});
    mPageTableCpu.assign(vkstorm::slang::kVsmMaxVirtualPages, 0u);
    mVirtualPageDirty.assign(vkstorm::slang::kVsmMaxVirtualPages, 0u);
    mPageWaitFrames.assign(vkstorm::slang::kVsmMaxVirtualPages, 0u);
    mVirtualPageReqFrame.assign(vkstorm::slang::kVsmMaxVirtualPages, 0u);
    mSlots.assign(kMaxPointSlots, PointLightSlot{});
    for (U32 i = 0; i < kMaxPointSlots; ++i)
    {
        mSlots[i].slotIndex = i;
    }
    mDrawableToSlot.clear();

    mReady = true;
    mLastDirtyShifts = LLShadowDirtyFeed::shifts();
    LLShadowDirtyFeed::setTracking(LLShadowDirtyFeed::Owner::Points, true);
    LL_INFOS("Shader") << "LLVirtualShadowMaps: initialized 8192x8192 D32F VSM pool ("
                       << kScenePages << " cached static pages, " << kScratchPages << " dynamic avatar overlay pages, up to "
                       << kMaxPointSlots << " simultaneous point lights at 256..1024 virtual face res)." << LL_ENDL;
    return true;
}

void LLVirtualShadowMaps::release()
{
    LLShadowDirtyFeed::setTracking(LLShadowDirtyFeed::Owner::Points, false);
    for (U32 i = 0; i < kRingFrames; ++i)
    {
        if (mLightingFences[i])
        {
            glDeleteSync(mLightingFences[i]);
            mLightingFences[i] = nullptr;
        }
    }
    for (U32 i = 0; i < kReadbackFrames; ++i)
    {
        if (mReadbackFences[i])
        {
            glDeleteSync(mReadbackFences[i]);
            mReadbackFences[i] = nullptr;
        }
    }
    if (mLightMetaSSBO)   { glDeleteBuffers(1, &mLightMetaSSBO);   mLightMetaSSBO = 0;   mLightMetaMapped = nullptr; }
    if (mPageTableSSBO)   { glDeleteBuffers(1, &mPageTableSSBO);   mPageTableSSBO = 0;   mPageTableMapped = nullptr; }
    if (mPageReqSSBO)     { glDeleteBuffers(1, &mPageReqSSBO);     mPageReqSSBO = 0; }
    if (mReadbackBuf)     { glDeleteBuffers(1, &mReadbackBuf);     mReadbackBuf = 0;     mReadbackMapped = nullptr; }
    if (mFbo)             { glDeleteFramebuffers(1, &mFbo);        mFbo = 0; }
    if (mAtlasTex)        { glDeleteTextures(1, &mAtlasTex);       mAtlasTex = 0; }
    if (mMarkProg)        { glDeleteProgram(mMarkProg);            mMarkProg = 0; }

    mDrawableToSlot.clear();
    mSlots.clear();
    mOverlays.clear();
    mPhysPages.clear();
    mPageTableCpu.clear();
    mVirtualPageDirty.clear();
    mVirtualPageReqFrame.clear();
    mPageWaitFrames.clear();

    mLightMetaStride = 0;
    mPageTableStride = 0;
    mReadbackStride  = 0;
    mRingSlot        = 0;
    mReadbackWrite   = 0;
    mReady           = false;
    mAttempted       = false;
}

void LLVirtualShadowMaps::freeLightSlot(U32 slot_idx)
{
    if (slot_idx >= mSlots.size())
    {
        return;
    }
    PointLightSlot& slot = mSlots[slot_idx];
    if (!slot.valid)
    {
        return;
    }
    if (slot.drawable.notNull())
    {
        mDrawableToSlot.erase(slot.drawable.get());
    }
    releasePages(slot_idx, false);
    slot.drawable = nullptr;
    slot.valid = false;
}

void LLVirtualShadowMaps::releasePages(U32 slot_idx, bool keep_requests)
{
    const U32 base_vp = slot_idx * kMaxPagesPerPoint;
    for (U32 i = 0; i < kMaxPagesPerPoint; ++i)
    {
        const U32 vp = base_vp + i;
        const U32 entry = mPageTableCpu[vp];
        if (entry & vkstorm::slang::kVsmPageAllocatedBit)
        {
            const U32 phys = entry & vkstorm::slang::kVsmPageIndexMask;
            if (phys < mPhysPages.size() && mPhysPages[phys].ownerVirtualPage == static_cast<S32>(vp))
            {
                mPhysPages[phys].ownerVirtualPage = -1;
            }
        }
        mPageTableCpu[vp] = 0u;
        mVirtualPageDirty[vp] = 0u;
        if (!keep_requests)
        {
            mVirtualPageReqFrame[vp] = 0u;
            mPageWaitFrames[vp] = 0u;
        }
    }
}

void LLVirtualShadowMaps::markSlotDirty(U32 slot_idx)
{
    const U32 axis = mSlots[slot_idx].pagesPerAxis;
    const U32 pages_per_face = axis * axis;
    const U32 base_vp = slot_idx * kMaxPagesPerPoint;
    for (U32 f = 0; f < kFacesPerPoint; ++f)
    {
        const U32 face_base = base_vp + f * kMaxPagesPerFace;
        for (U32 p = 0; p < pages_per_face; ++p)
        {
            mVirtualPageDirty[face_base + p] = 1u;
        }
    }
}

void LLVirtualShadowMaps::remapSlotRequests(U32 slot_idx, U32 old_axis, U32 new_axis)
{
    if (old_axis == new_axis || old_axis == 0u || new_axis == 0u)
    {
        return;
    }
    const U32 base_vp = slot_idx * kMaxPagesPerPoint;
    std::array<U32, kMaxPagesPerFace> old_req{};
    for (U32 f = 0; f < kFacesPerPoint; ++f)
    {
        const U32 face_base = base_vp + f * kMaxPagesPerFace;
        old_req.fill(0u);
        for (U32 p = 0; p < old_axis * old_axis && p < kMaxPagesPerFace; ++p)
        {
            old_req[p] = mVirtualPageReqFrame[face_base + p];
        }
        for (U32 p = 0; p < kMaxPagesPerFace; ++p)
        {
            mVirtualPageReqFrame[face_base + p] = 0u;
            mPageWaitFrames[face_base + p] = 0u;
        }
        for (U32 ny = 0; ny < new_axis; ++ny)
        {
            const U32 oy0 = (ny * old_axis) / new_axis;
            const U32 oy1 = std::min(old_axis, std::max(oy0 + 1u, ((ny + 1u) * old_axis + new_axis - 1u) / new_axis));
            for (U32 nx = 0; nx < new_axis; ++nx)
            {
                const U32 ox0 = (nx * old_axis) / new_axis;
                const U32 ox1 = std::min(old_axis, std::max(ox0 + 1u, ((nx + 1u) * old_axis + new_axis - 1u) / new_axis));
                U32 best = 0u;
                for (U32 oy = oy0; oy < oy1; ++oy)
                {
                    for (U32 ox = ox0; ox < ox1; ++ox)
                    {
                        best = llmax(best, old_req[oy * old_axis + ox]);
                    }
                }
                mVirtualPageReqFrame[face_base + ny * new_axis + nx] = best;
            }
        }
    }
}

void LLVirtualShadowMaps::forget(const LLDrawable* drawable)
{
    if (!drawable || mDrawableToSlot.empty())
    {
        return;
    }
    auto it = mDrawableToSlot.find(drawable);
    if (it != mDrawableToSlot.end())
    {
        freeLightSlot(it->second);
    }
}

S32 LLVirtualShadowMaps::shadowViewBaseFor(const LLDrawable* drawable) const
{
    if (!active() || !drawable)
    {
        return -1;
    }
    auto it = mDrawableToSlot.find(drawable);
    if (it == mDrawableToSlot.end() || mSlots[it->second].lastSeenFrame != mFrameCounter)
    {
        return -1;
    }
    return static_cast<S32>(it->second * kFacesPerPoint);
}

S32 LLVirtualShadowMaps::allocatePhysicalPage(S32 virtual_page_idx, const std::vector<U8>& admitted)
{
    // 1. Prefer a free physical page
    S32 lru_idx = -1;
    U32 oldest_frame = 0xFFFFFFFFu;
    for (U32 i = 0; i < mPhysPages.size(); ++i)
    {
        if (mPhysPages[i].ownerVirtualPage < 0)
        {
            lru_idx = static_cast<S32>(i);
            break;
        }
        if (admitted[static_cast<U32>(mPhysPages[i].ownerVirtualPage)]) continue;
        if (mPhysPages[i].lastUsedFrame < oldest_frame)
        {
            oldest_frame = mPhysPages[i].lastUsedFrame;
            lru_idx = static_cast<S32>(i);
        }
    }
    if (lru_idx < 0)
    {
        return -1;
    }
    PhysicalPage& p = mPhysPages[static_cast<U32>(lru_idx)];
    if (p.ownerVirtualPage >= 0 && static_cast<U32>(p.ownerVirtualPage) < mPageTableCpu.size())
    {
        mPageTableCpu[static_cast<U32>(p.ownerVirtualPage)] = 0u;
    }
    p.ownerVirtualPage = virtual_page_idx;
    p.lastUsedFrame = mFrameCounter;
    mPageTableCpu[static_cast<U32>(virtual_page_idx)] =
        vkstorm::slang::kVsmPageAllocatedBit | (static_cast<U32>(lru_idx) & vkstorm::slang::kVsmPageIndexMask);
    return lru_idx;
}

void LLVirtualShadowMaps::harvestReadbacks()
{
    for (U32 i = 0; i < kReadbackFrames; ++i)
    {
        if (!mReadbackFences[i])
        {
            continue;
        }
        const GLenum wait_res = glClientWaitSync(mReadbackFences[i], 0, 0);
        if (wait_res == GL_ALREADY_SIGNALED || wait_res == GL_CONDITION_SATISFIED)
        {
            glDeleteSync(mReadbackFences[i]);
            mReadbackFences[i] = nullptr;

            const U32* req = reinterpret_cast<const U32*>(mReadbackMapped + i * mReadbackStride);
            const U32 req_frame = mReadbackFrame[i];
            constexpr U32 total_vp = kMaxPointSlots * kMaxPagesPerPoint;
            for (U32 vp = 0; vp < total_vp; ++vp)
            {
                if (req[vp] != 0u)
                {
                    const PointLightSlot& owner = mSlots[vp / kMaxPagesPerPoint];
                    if (!owner.valid || req_frame < owner.assignedFrame || req_frame < owner.axisChangedFrame)
                    {
                        continue;
                    }
                    const U32 local_p = vp % kMaxPagesPerFace;
                    if (local_p >= owner.pagesPerAxis * owner.pagesPerAxis)
                    {
                        continue;
                    }
                    mVirtualPageReqFrame[vp] = llmax(mVirtualPageReqFrame[vp], req_frame);
                    const U32 entry = mPageTableCpu[vp];
                    if (entry & vkstorm::slang::kVsmPageAllocatedBit)
                    {
                        const U32 phys = entry & vkstorm::slang::kVsmPageIndexMask;
                        if (phys < mPhysPages.size())
                        {
                            mPhysPages[phys].lastUsedFrame = llmax(mPhysPages[phys].lastUsedFrame, req_frame);
                        }
                    }
                }
            }
        }
    }
}

void LLVirtualShadowMaps::renderVirtualPage(const PointLightSlot& slot,
                                            U32 face,
                                            U32 px,
                                            U32 py,
                                            U32 phys_idx,
                                            LLCamera& base_cam, bool pose, U32 width, U32 height)
{
    const F32 near_clip = 0.05f;
    const F32 far_clip  = llmax(slot.radius * 1.5f, near_clip + 0.5f);

    glm::mat4 view;
    build_face_view(slot.originAgent, face, view);
    LLVector3 face_r, face_u, face_look;
    vsm_cube_basis(face, face_r, face_u, face_look);

    // Sub-frustum for exact (px, py) tile of the 90-degree cube face ([-1, 1] split into slot.pagesPerAxis steps).
    // The scratch row is reused for full scene faces before pose compositing.
    if (phys_idx < kScenePages) width = height = 1u;
    const F32 step = 2.f / static_cast<F32>(slot.pagesPerAxis);
    const F32 l = (-1.0f + static_cast<F32>(px) * step) * near_clip;
    const F32 r = (-1.0f + static_cast<F32>(px + width) * step) * near_clip;
    const F32 b = (-1.0f + static_cast<F32>(py) * step) * near_clip;
    const F32 t = (-1.0f + static_cast<F32>(py + height) * step) * near_clip;
    const glm::mat4 proj = glm::frustum(l, r, b, t, near_clip, far_clip);

    const S32 phys_x = static_cast<S32>((phys_idx & (vkstorm::slang::kVsmPoolPagesPerAxis - 1u)) * vkstorm::slang::kVsmPageSize);
    const S32 phys_y = static_cast<S32>((phys_idx / vkstorm::slang::kVsmPoolPagesPerAxis) * vkstorm::slang::kVsmPageSize);
    const S32 w = static_cast<S32>(vkstorm::slang::kVsmPageSize * width);
    const S32 h = static_cast<S32>(vkstorm::slang::kVsmPageSize * height);

    glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
    LLRenderTarget::sCurFBO = mFbo;
    gGLViewport[0] = phys_x;
    gGLViewport[1] = phys_y;
    gGLViewport[2] = w;
    gGLViewport[3] = h;
    glViewport(phys_x, phys_y, w, h);
    LLRenderTarget::sCurResX = static_cast<U32>(w);
    LLRenderTarget::sCurResY = static_cast<U32>(h);
    // Anchor alpha dithering in virtual face texels, even for direct single-page draws.
    LLLocalShadowGL::setTileOrigin(F32(phys_x) - F32(px * vkstorm::slang::kVsmPageSize),
                                   F32(phys_y) - F32(py * vkstorm::slang::kVsmPageSize));

    {
        LLGLEnable scissor(GL_SCISSOR_TEST);
        glScissor(phys_x, phys_y, w, h);
        if (!pose) // pose draws over the copied scene depths
        {
            LLGLDepthTest depth(GL_TRUE, GL_TRUE, GL_LESS);
            glClear(GL_DEPTH_BUFFER_BIT);
        }

        set_current_modelview(view);
        // Cull spatial groups & avatars with the full 90-degree cube-face frustum so rigged
        // meshes whose bounding boxes straddle a page edge are never falsely culled;
        // GPU rasterization still uses the exact (px, py) sub-frustum `proj`.
        const glm::mat4 face_proj = glm::frustum(-near_clip, near_clip, -near_clip, near_clip, near_clip, far_clip);
        set_current_projection(face_proj);
        set_last_modelview(view);
        set_last_projection(face_proj);

        LLCamera shadow_cam = base_cam;
        shadow_cam.setNear(near_clip);
        shadow_cam.setFar(far_clip);
        shadow_cam.setOrigin(slot.originAgent);
        shadow_cam.setAxes(face_look, -face_r, face_u);
        LLViewerCamera::updateFrustumPlanes(shadow_cam, false, false, true);

        set_current_projection(proj);
        set_last_projection(proj);

        static LLCullResult result;
        LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_SPOT_SHADOW0;
        LLPipeline::sLocalShadowPass = pose ? LLPipeline::LOCAL_SHADOW_DYNAMIC : LLPipeline::LOCAL_SHADOW_VSM;
        LLPipeline::RenderSpotLight = slot.drawable;
        // depth_clamp=false: never clamp nearby lamp fixture geometry to z=0
        gPipeline.renderShadow(view, proj, shadow_cam, result, /*depth_clamp=*/false, /*has_trans=*/false);
        LLPipeline::RenderSpotLight = nullptr;
        LLPipeline::sLocalShadowPass = LLPipeline::LOCAL_SHADOW_NONE;
        gGL.flush();
    }
}

void LLVirtualShadowMaps::update(LLCamera& camera)
{
    if (!active() || LLApp::isExiting() || gCubeSnapshot || LLPipeline::sReflectionRender)
    {
        return;
    }

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    ++mFrameCounter;
    // Hysteresis for last frame's overlay owners avoids swaps between
    // similarly weighted lights as avatars dance across their bisector.
    std::array<bool, kMaxPointSlots> prev_self{};
    std::array<bool, kMaxPointSlots> prev_remote{};
    for (const Overlay& entry : mOverlays)
    {
        if (entry.local) prev_self[entry.vp / kMaxPagesPerPoint] = true;
        else prev_remote[entry.vp / kMaxPagesPerPoint] = true;
    }
    mOverlays.clear();

    // 1. Non-blocking readback of any completed main-camera GPU page-request buffer
    harvestReadbacks();

    // 2. Refresh active point-light virtual slots ranked by luminous importance + residency hysteresis
    // so tiny decorative bar LEDs never evict major room lamps.
    const LLVector3 cam_pos = camera.getOrigin();
    struct Candidate
    {
        F32 score;
        F32 distSq;
        LLDrawable* drawable;
    };
    std::vector<Candidate> candidates;
    for (auto it = gPipeline.mNearbyLights.begin(); it != gPipeline.mNearbyLights.end(); ++it)
    {
        LLDrawable* d = it->drawable;
        if (!eligible_vsm_point_light(d))
        {
            continue;
        }
        LLVOVolume* vol = d->getVOVolume();
        const F32 dist_sq = (d->getPositionAgent() - cam_pos).magVecSquared();
        const F32 power = std::sqrt(vol->getLightLinearColor().magVecSquared());
        const F32 rad = vol->getLightRadius();
        const bool resident = mDrawableToSlot.find(d) != mDrawableToSlot.end();
        const F32 score = ((power * rad) / (1.0f + dist_sq * 0.12f)) * (resident ? 1.25f : 1.0f);
        candidates.push_back({ score, dist_sq, d });
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.distSq < b.distSq;
    });

    const size_t limit = std::min<size_t>(candidates.size(), kMaxPointSlots);
    // Protect the entire selected set before admitting newcomers.
    for (size_t i = 0; i < limit; ++i)
    {
        const auto found = mDrawableToSlot.find(candidates[i].drawable);
        if (found != mDrawableToSlot.end()) mSlots[found->second].lastSeenFrame = mFrameCounter;
    }
    for (size_t i = 0; i < limit; ++i)
    {
        LLDrawable* d = candidates[i].drawable;
        LLVOVolume* vol = d->getVOVolume();
        const LLVector3 pos = d->getPositionAgent();
        const F32 rad = vol->getLightRadius();
        const F32 dist_sq = candidates[i].distSq;

        auto found = mDrawableToSlot.find(d);
        if (found != mDrawableToSlot.end())
        {
            PointLightSlot& s = mSlots[found->second];
            const U32 new_axis = choose_pages_per_axis(dist_sq, rad, s.pagesPerAxis);
            const F32 pos_delta_sq = (s.originAgent - pos).magVecSquared();
            const F32 rad_delta = std::fabs(s.radius - rad);
            if (new_axis != s.pagesPerAxis)
            {
                const U32 old_axis = s.pagesPerAxis;
                s.originAgent = pos;
                s.radius = rad;
                s.pagesPerAxis = new_axis;
                s.axisChangedFrame = mFrameCounter;
                remapSlotRequests(s.slotIndex, old_axis, new_axis);
                releasePages(s.slotIndex, /*keep_requests=*/true);
                markSlotDirty(s.slotIndex);
            }
            else if (pos_delta_sq > 0.04f || rad_delta > llmax(0.25f, s.radius * 0.20f))
            {
                // Large teleport/edit (> 20 cm or > 20% radius): drop old projection depth while keeping demand.
                s.originAgent = pos;
                s.radius = rad;
                releasePages(s.slotIndex, /*keep_requests=*/true);
                markSlotDirty(s.slotIndex);
            }
            else if (pos_delta_sq > 1.0e-5f || rad_delta > 0.01f)
            {
                // Minor scripted flicker or smooth motion: refresh resident pages in-place without
                // unallocating them so the room never blinks unshadowed while waiting for service.
                s.originAgent = pos;
                s.radius = rad;
                markSlotDirty(s.slotIndex);
            }
        }
        else
        {
            // Find a free or oldest-unseen slot
            U32 pick = kMaxPointSlots;
            U32 oldest = mFrameCounter;
            for (U32 s_idx = 0; s_idx < kMaxPointSlots; ++s_idx)
            {
                if (!mSlots[s_idx].valid)
                {
                    pick = s_idx;
                    break;
                }
                if (mSlots[s_idx].lastSeenFrame < oldest)
                {
                    oldest = mSlots[s_idx].lastSeenFrame;
                    pick = s_idx;
                }
            }
            if (pick < kMaxPointSlots)
            {
                if (mSlots[pick].valid)
                {
                    freeLightSlot(pick);
                }
                PointLightSlot& s = mSlots[pick];
                s.drawable = d;
                s.originAgent = pos;
                s.radius = rad;
                s.pagesPerAxis = choose_pages_per_axis(dist_sq, rad, 0u);
                s.lastSeenFrame = mFrameCounter;
                s.assignedFrame = mFrameCounter;
                s.axisChangedFrame = mFrameCounter;
                s.valid = true;
                mDrawableToSlot[d] = pick;
                markSlotDirty(pick);
            }
        }
    }

    // Retire lights not seen for > 30 frames
    for (U32 s_idx = 0; s_idx < kMaxPointSlots; ++s_idx)
    {
        if (mSlots[s_idx].valid && (mFrameCounter - mSlots[s_idx].lastSeenFrame) > 30u)
        {
            freeLightSlot(s_idx);
        }
    }

    // Invalidate resident pages when scene geometry is added, removed, edited, or finishes loading
    {
        std::vector<const LLViewerObject*> lamp_roots;
        for (const PointLightSlot& s : mSlots)
        {
            if (s.valid && s.drawable.notNull())
            {
                if (const LLViewerObject* obj = s.drawable->getVObj())
                {
                    const LLViewerObject* root = obj->getRootEdit();
                    lamp_roots.push_back(root ? root : obj);
                }
            }
        }
        LLShadowDirtyFeed::setLampRoots(LLShadowDirtyFeed::Owner::Points, lamp_roots);

        const auto& dirty_boxes = LLShadowDirtyFeed::beginFrame();
        const U32 cur_shifts = LLShadowDirtyFeed::shifts();
        const bool all_dirty = LLShadowDirtyFeed::everything() || (cur_shifts != mLastDirtyShifts);
        mLastDirtyShifts = cur_shifts;

        if (all_dirty)
        {
            std::fill(mVirtualPageDirty.begin(), mVirtualPageDirty.end(), 1u);
        }
        else if (!dirty_boxes.empty())
        {
            LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("VSM invalidate resident pages");
            std::vector<llprojectorpool::TileVolume> volumes;
            volumes.reserve(mPhysPages.size());
            for (const PhysicalPage& physical : mPhysPages)
            {
                if (physical.ownerVirtualPage < 0) continue;
                const U32 vp = static_cast<U32>(physical.ownerVirtualPage);
                if (mVirtualPageDirty[vp]) continue;
                const auto& light = mSlots[vp / kMaxPagesPerPoint];
                if (!light.valid) continue;
                const U32 axis = light.pagesPerAxis;
                const U32 local_p = vp % kMaxPagesPerFace;
                if (local_p >= axis * axis) continue;
                LLVector3 right, up, look;
                vsm_cube_basis((vp / kMaxPagesPerFace) % kFacesPerPoint, right, up, look);
                const F32 step = 2.f / static_cast<F32>(axis);
                const F32 x = -1.f + static_cast<F32>(local_p % axis) * step;
                const F32 y = -1.f + static_cast<F32>(local_p / axis) * step;
                volumes.push_back({ vp, llprojectorpool::makeFrustumPyramid(light.originAgent.mV,
                    look.mV, right.mV, up.mV, x, x + step, y, y + step, 0.05f, llmax(0.55f, light.radius * 1.5f)) });
            }
            llprojectorpool::ChangeIndex index;
            index.rebuild(volumes);
            std::vector<llprojectorpool::Hit> hits;
            index.apply(dirty_boxes, false, hits);
            for (const auto& hit : hits) mVirtualPageDirty[hit.key] = 1u;
        }
    }

    // Static scene pages (kScenePages) contain world environment only (zero avatars, zero attachments,
    // zero animesh). Dynamic avatars (local, remote, and standalone animesh) composite at current-frame
    // pose into the transient 1024-page overlay strip every frame.
    constexpr U32 kReqVisibleWindowFrames = 14u;
    constexpr U8 kSelf = 1u;
    constexpr U8 kOther = 2u;
    struct Caster
    {
        llprojectorpool::Aabb box;
        LLVector3 pos;
        F32 camDistSq;
        const LLVOAvatar* avatar;
        U8 mask;
    };
    static LLCachedControl<bool> friends_only(gSavedSettings, "RenderAvatarFriendsOnly", false);
    std::vector<Caster> casters;
    LLVector3 self_pos = cam_pos;
    for (LLCharacter* ch : LLCharacter::sInstances)
    {
        LLVOAvatar* av = static_cast<LLVOAvatar*>(ch);
        if (!av || av->isDead() || av->mDrawable.isNull() || av->isUIAvatar() ||
            (!av->isSelf() && av->isTooSlow()) || av->isImpostor() ||
            (av->isControlAvatar() && static_cast<const LLControlAvatar*>(av)->getAttachedAvatar() != nullptr) ||
            av->getOverallAppearance() != LLVOAvatar::AOA_NORMAL ||
            (friends_only() && !av->isControlAvatar() && !av->isSelf() && !av->isBuddy()))
        {
            continue;
        }
        const LLVector3 pos = av->getPositionAgent();
        if (av->isSelf())
        {
            self_pos = pos;
        }
        Caster c{};
        c.avatar = av;
        c.pos = pos;
        c.camDistSq = (pos - cam_pos).magVecSquared();
        c.mask = av->isSelf() ? kSelf : kOther;
        const bool valid_box = LLShadowDirtyFeed::extentsOf(av->mDrawable.get(), c.box);
        for (int i = 0; i < 3; ++i)
        {
            const F32 half = i == 2 ? 1.25f : 0.4f;
            const F32 lo = pos.mV[i] - half, hi = pos.mV[i] + half;
            c.box.lo[i] = valid_box ? llmin(lo, c.box.lo[i] - 0.25f) : lo;
            c.box.hi[i] = valid_box ? llmax(hi, c.box.hi[i] + 0.25f) : hi;
        }
        if (av->isControlAvatar())
        {
            const LLControlAvatar* cav = static_cast<const LLControlAvatar*>(av);
            if (cav->mRootVolp && cav->mRootVolp->mDrawable.notNull())
            {
                const LLDrawable* src = cav->mRootVolp->mDrawable->getSpatialBridge()
                    ? static_cast<const LLDrawable*>(cav->mRootVolp->mDrawable->getSpatialBridge())
                    : cav->mRootVolp->mDrawable.get();
                llprojectorpool::Aabb vbox{};
                if (LLShadowDirtyFeed::extentsOf(const_cast<LLDrawable*>(src), vbox))
                {
                    for (int i = 0; i < 3; ++i)
                    {
                        c.box.lo[i] = llmin(c.box.lo[i], vbox.lo[i] - 0.25f);
                        c.box.hi[i] = llmax(c.box.hi[i], vbox.hi[i] + 0.25f);
                    }
                }
            }
        }
        casters.push_back(c);
    }

    // 3. Rank static page residency by camera-distance-weighted light importance and schedule
    // two-tier current-pose overlays (Tier 1: atomic local avatar, Tier 2: screen-requested remote avatars).
    struct PageJob
    {
        U32 slotIdx;
        U32 face;
        U32 vp;
        bool unallocated;
        F32 camDistSq;
        U32 priority;
    };
    struct Demand { U32 vp, request; bool local; F32 weight; };
    std::vector<Demand> demand;
    demand.reserve(kScenePages);
    namespace pose = vkstorm::vsmpose;
    static_assert(pose::kMaxAxis == kMaxPagesPerFaceAxis && pose::kFaces == kFacesPerPoint &&
                  pose::kWidth == vkstorm::slang::kVsmPoolPagesPerAxis &&
                  pose::kScratchRows == kScratchRows);
    std::vector<pose::Light> pose_lights;
    std::vector<PageJob> jobs;
    std::vector<const Caster*> nearby;
    std::array<std::vector<const Caster*>, kMaxPointSlots * kFacesPerPoint> slot_face_casters{};
    std::vector<U8> self_overlay_vp(kMaxPointSlots * kMaxPagesPerPoint, 0u);
    for (const PointLightSlot& s : mSlots)
    {
        if (!s.valid || s.lastSeenFrame != mFrameCounter)
        {
            continue;
        }
        const U32 axis = s.pagesPerAxis;
        const U32 pages_per_face = axis * axis;
        const F32 dist_sq = (s.originAgent - cam_pos).magVecSquared();
        const U32 base_vp = s.slotIndex * kMaxPagesPerPoint;
        const F32 far_clip = llmax(0.55f, s.radius * 1.5f);
        const LLVOVolume* volume = s.drawable->getVOVolume();
        const F32 power = volume ? std::sqrt(volume->getLightLinearColor().magVecSquared()) : 0.f;
        const F32 falloff = volume ? volume->getLightFalloff(0.5f) : 0.f;
        const F32 cam_weight = (power * far_clip) / (1.0f + dist_sq * 0.15f);

        const F32 self_range = std::sqrt((s.originAgent - self_pos).magVecSquared()) / far_clip;
        const F32 self_factor = std::clamp((1.f - self_range) / (1.f + falloff), 0.f, 1.f);
        const F32 self_contrib = power * self_factor * self_factor;
        const bool held_self = prev_self[s.slotIndex] && s.assignedFrame != mFrameCounter;
        const bool held_remote = prev_remote[s.slotIndex] && s.assignedFrame != mFrameCounter;
        pose::Light self_light{ s.slotIndex, 10000.f + self_contrib * (held_self ? 1.15f : 1.f), {}, axis, /*atomic=*/true };
        pose::Light remote_light{ s.slotIndex, 0.f, {}, axis, /*atomic=*/false };
        bool has_self_pose = false;
        bool has_remote_pose = false;
        F32 max_remote_weight = 0.f;

        llprojectorpool::Aabb bounds{};
        for (int i = 0; i < 3; ++i)
        {
            bounds.lo[i] = s.originAgent.mV[i] - far_clip;
            bounds.hi[i] = s.originAgent.mV[i] + far_clip;
        }
        nearby.clear();
        const Caster* local_caster = nullptr;
        for (const Caster& c : casters)
        {
            if (!llprojectorpool::overlaps(bounds, c.box)) continue;
            nearby.push_back(&c);
            if (c.mask == kSelf) local_caster = &c;
        }
        bool light_has_request = false;
        if (local_caster && self_contrib > 0.f)
        {
            for (U32 f = 0; f < kFacesPerPoint && !light_has_request; ++f)
            {
                const U32 face_base = base_vp + f * kMaxPagesPerFace;
                for (U32 p = 0; p < pages_per_face; ++p)
                {
                    const U32 req = mVirtualPageReqFrame[face_base + p];
                    if (req && mFrameCounter - req <= kReqVisibleWindowFrames)
                    {
                        light_has_request = true;
                        break;
                    }
                }
            }
        }
        for (U32 f = 0; f < kFacesPerPoint; ++f)
        {
            uint64_t self_pages = 0;
            uint64_t remote_pages = 0;
            const U32 face_base = base_vp + f * kMaxPagesPerFace;
            auto& fc = slot_face_casters[s.slotIndex * kFacesPerPoint + f];
            LLVector3 right, up, look;
            vsm_cube_basis(f, right, up, look);
            const F32 step = 2.f / static_cast<F32>(axis);
            auto page_frustum = [&](U32 px, U32 py) {
                const F32 x = -1.f + static_cast<F32>(px) * step;
                const F32 y = -1.f + static_cast<F32>(py) * step;
                return llprojectorpool::makeFrustumPyramid(s.originAgent.mV, look.mV, right.mV,
                    up.mV, x, x + step, y, y + step, 0.05f, far_clip);
            };
            // Pre-cover every virtual page intersecting the local avatar on any active
            // visible light without waiting 2-3 frames for GPU page-request readback.
            if (light_has_request && local_caster)
            {
                const auto full_face = llprojectorpool::makeFrustumPyramid(
                    s.originAgent.mV, look.mV, right.mV, up.mV, -1.f, 1.f, -1.f, 1.f, 0.05f, far_clip);
                if (llprojectorpool::intersects(full_face, local_caster->box))
                {
                    for (U32 py = 0; py < axis; ++py)
                    {
                        for (U32 px = 0; px < axis; ++px)
                        {
                            if (llprojectorpool::intersects(page_frustum(px, py), local_caster->box))
                            {
                                self_pages |= uint64_t(1) << (py * axis + px);
                            }
                        }
                    }
                    if (self_pages && std::find(fc.begin(), fc.end(), local_caster) == fc.end())
                    {
                        fc.push_back(local_caster);
                    }
                }
            }
            for (U32 py = 0; py < axis; ++py)
            {
                for (U32 px = 0; px < axis; ++px)
                {
                    const U32 local_p = py * axis + px;
                    const U32 vp = face_base + local_p;
                    const U32 request = mVirtualPageReqFrame[vp];
                    if (!request || mFrameCounter - request > kReqVisibleWindowFrames)
                    {
                        mPageWaitFrames[vp] = 0u;
                        continue;
                    }
                    const U32 entry = mPageTableCpu[vp];
                    const bool allocated = (entry & vkstorm::slang::kVsmPageAllocatedBit) != 0u;
                    U8 mask = 0;
                    if (!nearby.empty())
                    {
                        const auto frustum = page_frustum(px, py);
                        for (const Caster* c : nearby)
                        {
                            if (!llprojectorpool::intersects(frustum, c->box)) continue;
                            mask |= c->mask;
                            if (std::find(fc.begin(), fc.end(), c) == fc.end())
                            {
                                fc.push_back(c);
                            }
                            if (c->mask == kOther)
                            {
                                const F32 r_range = std::sqrt((s.originAgent - c->pos).magVecSquared()) / far_clip;
                                const F32 r_factor = std::clamp((1.f - r_range) / (1.f + falloff), 0.f, 1.f);
                                const F32 r_w = (power * r_factor * r_factor) / (1.f + 0.04f * c->camDistSq);
                                max_remote_weight = llmax(max_remote_weight, r_w);
                            }
                        }
                    }
                    const uint64_t bit = uint64_t(1) << local_p;
                    if (mask & kSelf) self_pages |= bit;
                    if (mask & kOther) remote_pages |= bit;

                    const bool local = (mask & kSelf) && self_contrib > 0.f;
                    const F32 weight = local ? (1000.f + self_contrib) : cam_weight;
                    demand.push_back({ vp, request, local, weight * (allocated ? 1.08f : 1.f) });
                    if (!allocated || mVirtualPageDirty[vp])
                    {
                        const U32 age = mPageWaitFrames[vp]++;
                        const bool current = mFrameCounter - request <= 6u;
                        const U32 near_boost = static_cast<U32>(16.f / (1.f + dist_sq * 0.05f));
                        const U32 priority = age + near_boost + (local ? 6u : 0u) +
                                             (!allocated && current ? 14u : 0u) + (current ? 2u : 0u);
                        jobs.push_back({ s.slotIndex, f, vp, !allocated, dist_sq, priority });
                    }
                }
            }
            if (self_pages && local_caster)
            {
                const uint64_t neighbours = pose::adjacentPages(self_pages, axis);
                for (U32 p = 0; p < pages_per_face; ++p)
                {
                    if (!(neighbours & (uint64_t(1) << p))) continue;
                    if (llprojectorpool::intersects(page_frustum(p % axis, p / axis), local_caster->box))
                    {
                        self_pages |= uint64_t(1) << p;
                    }
                }
            }
            remote_pages &= ~self_pages;
            for (U32 p = 0; p < pages_per_face; ++p)
            {
                if (self_pages & (uint64_t(1) << p))
                {
                    self_overlay_vp[face_base + p] = 1u;
                }
            }
            self_light.masks[f] = self_pages;
            remote_light.masks[f] = remote_pages;
            has_self_pose |= self_pages != 0;
            has_remote_pose |= remote_pages != 0;
        }
        if (has_self_pose && std::isfinite(self_light.weight))
        {
            pose_lights.push_back(self_light);
        }
        remote_light.weight = max_remote_weight * (held_remote ? 1.35f : 1.f);
        if (has_remote_pose && remote_light.weight > 0.f && std::isfinite(remote_light.weight))
        {
            pose_lights.push_back(remote_light);
        }
    }

    LL_PROFILE_PLOT("VSM requested pages", static_cast<int64_t>(demand.size()));
    if (jobs.empty() && pose_lights.empty())
    {
        return;
    }

    std::vector<U8> admitted(mPageTableCpu.size(), 0u);
    if (demand.size() > kScenePages)
    {
        std::nth_element(demand.begin(), demand.begin() + kScenePages, demand.end(),
            [this](const Demand& a, const Demand& b) {
                const U32 age_a = mFrameCounter - a.request;
                const U32 age_b = mFrameCounter - b.request;
                if (age_a != age_b && (age_a >= 6u || age_b >= 6u)) return age_a < age_b;
                if (a.local != b.local) return a.local;
                if (a.weight != b.weight) return a.weight > b.weight;
                return a.vp < b.vp;
            });
        demand.resize(kScenePages);
    }
    for (const Demand& page : demand) admitted[page.vp] = 1u;
    jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [&](const PageJob& job) {
        if (admitted[job.vp]) return false;
        mPageWaitFrames[job.vp] = 0u;
        return true;
    }), jobs.end());

    std::sort(jobs.begin(), jobs.end(), [](const PageJob& a, const PageJob& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        if (a.camDistSq != b.camDistSq) return a.camDistSq < b.camDistSq;
        return a.vp < b.vp;
    });

    // Coalesce admitted jobs by cube face using a 64-bit page mask (up to 8x8 = 64 pages/face).
    struct SceneFace
    {
        U32 slot, face;
        uint64_t pages = 0;
        bool cold = false;
    };
    static_assert(kMaxPagesPerFace <= 64);
    std::vector<SceneFace> scene_faces;
    std::array<U32, kMaxPointSlots * kFacesPerPoint> by_face{};
    for (const PageJob& job : jobs)
    {
        U32& index = by_face[job.vp / kMaxPagesPerFace];
        if (!index)
        {
            scene_faces.push_back({ job.slotIdx, job.face });
            index = static_cast<U32>(scene_faces.size());
        }
        SceneFace& face = scene_faces[index - 1u];
        const U32 local_p = job.vp % kMaxPagesPerFace;
        face.pages |= uint64_t(1) << local_p;
        face.cold |= job.unallocated;
    }

    // Unbind VSM atlas from any texture unit before drawing into mFbo
    for (U32 u = 0; u < LL_NUM_TEXTURE_LAYERS; ++u)
    {
        LLTexUnit* tu = gGL.getTexUnit(u);
        if (tu && tu->getCurrTexture() == mAtlasTex)
        {
            tu->unbind(tu->getCurrType());
        }
    }

    LLLocalShadowGL::Scope gl_scope;
    const auto* saved_avatars = LLPipeline::sLocalShadowAvatars;
    LLPipeline::sLocalShadowAvatars = nullptr;
    constexpr U32 stride = vkstorm::slang::kVsmPoolPagesPerAxis;
    constexpr U32 size = vkstorm::slang::kVsmPageSize;
    auto copy_page = [&](U32 src, U32 dst) {
        glCopyImageSubData(mAtlasTex, GL_TEXTURE_2D, 0, (src % stride) * size, (src / stride) * size, 0,
                           mAtlasTex, GL_TEXTURE_2D, 0, (dst % stride) * size, (dst / stride) * size, 0, size, size, 1);
    };
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("VSM scene faces");
        LL_PROFILE_GPU_ZONE("VSM scene faces");
        const F64 start_sec = LLTimer::getTotalSeconds();
        U32 rendered = 0;
        U32 spare = demand.size() + kMaxPagesPerFrame < kScenePages ? 8u : 0u;
        for (const SceneFace& face : scene_faces)
        {
            const F32 elapsed = F32((LLTimer::getTotalSeconds() - start_sec) * 1000.0);
            if (rendered && (elapsed >= (face.cold ? 6.f : kPageBudgetMs) ||
                             rendered >= (face.cold ? 128u : kMaxPagesPerFrame))) break;
            const PointLightSlot& light = mSlots[face.slot];
            const U32 axis = light.pagesPerAxis;
            const U32 pages_per_face = axis * axis;
            const bool grouped = (face.pages & (face.pages - uint64_t(1))) != 0;
            if (grouped) renderVirtualPage(light, face.face, 0, 0, kScenePages, camera, false, axis, axis);
            const U32 base = face.slot * kMaxPagesPerPoint + face.face * kMaxPagesPerFace;
            for (U32 page = 0; page < pages_per_face; ++page)
            {
                const uint64_t bit = uint64_t(1) << page;
                if (!(face.pages & bit)) continue;
                const U32 vp = base + page;
                const U32 entry = mPageTableCpu[vp];
                const S32 dest = (entry & vkstorm::slang::kVsmPageAllocatedBit)
                    ? static_cast<S32>(entry & vkstorm::slang::kVsmPageIndexMask)
                    : allocatePhysicalPage(static_cast<S32>(vp), admitted);
                if (dest < 0) continue;
                const U32 phys = static_cast<U32>(dest);
                const U32 x = page % axis, y = page / axis;
                if (grouped) copy_page(kScenePages + x + y * stride, phys);
                else renderVirtualPage(light, face.face, x, y, phys, camera);
                mPageWaitFrames[vp] = 0u;
                mPhysPages[phys].lastUsedFrame = mFrameCounter;
                mVirtualPageDirty[vp] = 0u;
                ++rendered;
            }
            if (grouped && spare)
            {
                const uint64_t neighbours = pose::adjacentPages(face.pages, axis);
                for (U32 p = 0; p < pages_per_face && spare; ++p)
                {
                    const U32 vp = base + p;
                    if (!(neighbours & (uint64_t(1) << p)) || admitted[vp] || mPageTableCpu[vp]) continue;
                    if (mVirtualPageReqFrame[vp] && mFrameCounter - mVirtualPageReqFrame[vp] <= kReqVisibleWindowFrames) continue;
                    const S32 dest = allocatePhysicalPage(static_cast<S32>(vp), admitted);
                    if (dest < 0) break;
                    const U32 phys = static_cast<U32>(dest);
                    copy_page(kScenePages + (p % axis) + (p / axis) * stride, phys);
                    mVirtualPageDirty[vp] = 0u;
                    admitted[vp] = 1u;
                    --spare;
                }
            }
        }
    }

    // Pack the requested rectangle of each dynamic-avatar face into the 16x64 scratch strip.
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("VSM local pose faces");
        LL_PROFILE_GPU_ZONE("VSM local pose faces");
        const auto draws = pose::layout(pose_lights);
        LL_PROFILE_PLOT("VSM pose lights requested", static_cast<int64_t>(pose_lights.size()));
        LL_PROFILE_PLOT("VSM pose faces drawn", static_cast<int64_t>(draws.size()));
        std::vector<const LLVOAvatar*> draw_avatars;
        std::vector<std::pair<F32, const LLVOAvatar*>> remote_candidates;
        constexpr size_t kMaxRemoteAvatarsPerFace = 8;
        for (const auto& face : draws)
        {
            const auto& fc = slot_face_casters[face.slot * kFacesPerPoint + face.face];
            if (fc.empty()) continue;
            draw_avatars.clear();
            remote_candidates.clear();
            const LLVector3 light_origin = mSlots[face.slot].originAgent;
            for (const Caster* c : fc)
            {
                if (c->mask == kSelf)
                {
                    draw_avatars.push_back(c->avatar);
                }
                else
                {
                    remote_candidates.emplace_back((c->pos - light_origin).magVecSquared(), c->avatar);
                }
            }
            if (remote_candidates.size() > kMaxRemoteAvatarsPerFace)
            {
                std::partial_sort(remote_candidates.begin(),
                                  remote_candidates.begin() + kMaxRemoteAvatarsPerFace,
                                  remote_candidates.end(),
                                  [](const auto& a, const auto& b) { return a.first < b.first; });
                remote_candidates.resize(kMaxRemoteAvatarsPerFace);
            }
            for (const auto& rc : remote_candidates)
            {
                draw_avatars.push_back(rc.second);
            }
            if (draw_avatars.empty()) continue;

            const U32 axis = face.axis;
            const U32 pages_per_face = axis * axis;
            const U32 first = kScenePages + face.offset;
            const U32 base = face.slot * kMaxPagesPerPoint + face.face * kMaxPagesPerFace;
            for (U32 page = 0; page < pages_per_face; ++page)
            {
                if (!(face.mask & (uint64_t(1) << page))) continue;
                const U32 vp = base + page;
                const U32 entry = mPageTableCpu[vp];
                const U32 dst = first + (page % axis - face.x) + (page / axis - face.y) * stride;
                if (entry & vkstorm::slang::kVsmPageAllocatedBit)
                {
                    copy_page(entry & vkstorm::slang::kVsmPageIndexMask, dst);
                }
                else
                {
                    constexpr F32 far_depth = 1.f;
                    glClearTexSubImage(mAtlasTex, 0, (dst % stride) * size, (dst / stride) * size,
                                       0, size, size, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &far_depth);
                }
                mOverlays.push_back({ vp, entry, vkstorm::slang::kVsmPageAllocatedBit | dst,
                                      self_overlay_vp[vp] != 0u });
            }
            LLPipeline::sLocalShadowAvatars = &draw_avatars;
            renderVirtualPage(mSlots[face.slot], face.face, face.x, face.y, first, camera,
                              true, face.width, face.height);
        }
    }
    LLPipeline::sLocalShadowAvatars = saved_avatars;
}

void LLVirtualShadowMaps::bindForLighting(const glm::mat4& view_mat)
{
    if (!mReady)
    {
        return;
    }
    const U32 slot = mRingSlot;
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("VSM upload slot wait");
        vkstorm::slang::waitForLightingSlot(mLightingFences[slot]);
    }

    const glm::mat4 inv_view = glm::inverse(view_mat);
    vkstorm::slang::VsmLightMeta* meta_dst =
        reinterpret_cast<vkstorm::slang::VsmLightMeta*>(mLightMetaMapped + slot * mLightMetaStride);
    std::memset(meta_dst, 0, sizeof(vkstorm::slang::VsmLightMeta) * vkstorm::slang::kVsmMaxViews);

    const F32 near_clip = 0.05f;

    for (const PointLightSlot& s : mSlots)
    {
        if (!s.valid)
        {
            continue;
        }
        const U32 axis = s.pagesPerAxis;
        const F32 virt_res = static_cast<F32>(axis * vkstorm::slang::kVsmPageSize);
        const F32 far_clip = llmax(s.radius * 1.5f, near_clip + 0.5f);
        const glm::mat4 proj = glm::frustum(-near_clip, near_clip, -near_clip, near_clip, near_clip, far_clip);
        for (U32 f = 0; f < kFacesPerPoint; ++f)
        {
            glm::mat4 face_view;
            build_face_view(s.originAgent, f, face_view);
            const glm::mat4 vp_mat = proj * face_view * inv_view; // camera view-space -> shadow clip space

            const U32 view_idx = s.slotIndex * kFacesPerPoint + f;
            vkstorm::slang::VsmLightMeta& m = meta_dst[view_idx];
            std::memcpy(m.viewProj, glm::value_ptr(vp_mat), sizeof(m.viewProj));
            m.clipParams[0] = near_clip;
            m.clipParams[1] = far_clip;
            m.clipParams[2] = virt_res;
            m.clipParams[3] = llclamp(far_clip / (virt_res * 1.25f), 0.004f, 0.025f);
            m.pageTableBase = s.slotIndex * kMaxPagesPerPoint + f * kMaxPagesPerFace;
            m.pagesPerAxis  = axis;
            m.flags         = 0u;
            m.pad0          = 0u;
        }
    }

    std::memcpy(mPageTableMapped + slot * mPageTableStride,
                mPageTableCpu.data(),
                sizeof(U32) * vkstorm::slang::kVsmMaxVirtualPages);

    // Redirect only this frame's lighting lookup. Never put scratch addresses
    // in the CPU table used by request readback, eviction and slot teardown.
    U32* table = reinterpret_cast<U32*>(mPageTableMapped + slot * mPageTableStride);
    for (const Overlay& overlay : mOverlays)
    {
        if (mPageTableCpu[overlay.vp] == overlay.source) table[overlay.vp] = overlay.destination;
    }

    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, vkstorm::slang::kBindingVsmLightMetaSSBO,
                      mLightMetaSSBO, slot * mLightMetaStride,
                      static_cast<GLsizeiptr>(sizeof(vkstorm::slang::VsmLightMeta) * vkstorm::slang::kVsmMaxViews));
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, vkstorm::slang::kBindingVsmPageTableSSBO,
                      mPageTableSSBO, slot * mPageTableStride,
                      static_cast<GLsizeiptr>(sizeof(U32) * vkstorm::slang::kVsmMaxVirtualPages));
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, vkstorm::slang::kBindingVsmPageReqSSBO,
                      mPageReqSSBO, 0,
                      static_cast<GLsizeiptr>(sizeof(U32) * vkstorm::slang::kVsmMaxVirtualPages));

    gGL.getTexUnit(13)->bindManual(LLTexUnit::TT_TEXTURE, mAtlasTex);
}

void LLVirtualShadowMaps::markVisiblePages(LLRenderTarget* gbuf, S32 vp_w, S32 vp_h)
{
    if (!active() || gCubeSnapshot || LLPipeline::sReflectionRender || !gbuf || vp_w <= 0 || vp_h <= 0)
    {
        return;
    }

    // Reap any readbacks that signaled during bindForLighting's waitForLightingSlot
    // so the 6-slot readback ring never drops a main-camera frame.
    harvestReadbacks();

    // Clear GPU request mask to 0 and synchronize before compute shader InterlockedOr writes
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("VSM clear requests");
        const U32 zero = 0u;
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, mPageReqSSBO);
        glClearBufferData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
    }

    // Use the same depth and normal inputs as the clustered lighting pass.
    gGL.getTexUnit(8)->bind(gbuf, true);
    gbuf->bindTexture(2, 10, LLTexUnit::TFO_POINT);
    glUseProgram(mMarkProg);
    const U32 half_w = static_cast<U32>((vp_w + 1) / 2);
    const U32 half_h = static_cast<U32>((vp_h + 1) / 2);
    glDispatchCompute((half_w + 7u) / 8u, (half_h + 7u) / 8u, 1u);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);

    // Async copy into next free readback slot (never stalls)
    const U32 rb = mReadbackWrite;
    if (!mReadbackFences[rb])
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("VSM submit readback");
        glBindBuffer(GL_COPY_READ_BUFFER, mPageReqSSBO);
        glBindBuffer(GL_COPY_WRITE_BUFFER, mReadbackBuf);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER,
                            0, rb * mReadbackStride,
                            static_cast<GLsizeiptr>(sizeof(U32) * vkstorm::slang::kVsmMaxVirtualPages));
        glBindBuffer(GL_COPY_READ_BUFFER, 0);
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
        mReadbackFrame[rb] = mFrameCounter;
        mReadbackFences[rb] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        mReadbackWrite = (rb + 1u) % kReadbackFrames;
    }
}

void LLVirtualShadowMaps::finishLighting()
{
    if (!mReady)
    {
        return;
    }
    gGL.getTexUnit(13)->unbind(LLTexUnit::TT_TEXTURE);
    mLightingFences[mRingSlot] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    mRingSlot = (mRingSlot + 1u) % kRingFrames;
}
