// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

#include "llviewerprecompiledheaders.h"

#include "llslangvsm.h"

#include "llapp.h"
#include "llcharacter.h"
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
#include "llvoavatar.h"
#include "llvovolume.h"
#include "pipeline.h"

#include <algorithm>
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
    if (volume->getLightRadius() < 2.0f || volume->getLightLinearColor().magVecSquared() < 0.015f)
    {
        return false;
    }
    if (volume->isAttachment() || volume->isHUDAttachment() || volume->getAvatar() != nullptr)
    {
        return false;
    }
    return true;
}

} // namespace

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

    // Allocate 4096x4096 D32F physical page pool (32x32 = 1024 pages of 128x128)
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
    glBufferStorage(GL_COPY_WRITE_BUFFER, mReadbackStride * kRingFrames, nullptr, kReadPersist);
    mReadbackMapped = static_cast<U8*>(glMapBufferRange(GL_COPY_WRITE_BUFFER, 0, mReadbackStride * kRingFrames, kReadPersist));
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
    LL_INFOS("Shader") << "LLVirtualShadowMaps: initialized 4096x4096 D32F VSM pool ("
                       << kScenePages << " cached pages, " << kFaceSlots << " temporary avatar faces, up to "
                       << kMaxPointSlots << " simultaneous point lights)." << LL_ENDL;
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
    const U32 base_vp = slot_idx * kPagesPerPoint;
    for (U32 i = 0; i < kPagesPerPoint; ++i)
    {
        const U32 vp = base_vp + i;
        const U32 entry = mPageTableCpu[vp];
        if (entry & vkstorm::slang::kVsmPageAllocatedBit)
        {
            const U32 phys = entry & vkstorm::slang::kVsmPageIndexMask;
            if (phys < mPhysPages.size() && mPhysPages[phys].ownerVirtualPage == static_cast<S32>(vp))
            {
                mPhysPages[phys].ownerVirtualPage = -1;
                mPhysPages[phys].avatarMask = 0;
            }
        }
        mPageTableCpu[vp] = 0u;
        mVirtualPageDirty[vp] = 0u;
        mVirtualPageReqFrame[vp] = 0u;
        mPageWaitFrames[vp] = 0u;
    }
    slot.drawable = nullptr;
    slot.valid = false;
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
    if (it == mDrawableToSlot.end())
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
    p.avatarMask = 0;
    mPageTableCpu[static_cast<U32>(virtual_page_idx)] =
        vkstorm::slang::kVsmPageAllocatedBit | (static_cast<U32>(lru_idx) & vkstorm::slang::kVsmPageIndexMask);
    return lru_idx;
}

void LLVirtualShadowMaps::renderVirtualPage(const PointLightSlot& slot,
                                            U32 face,
                                            U32 px,
                                            U32 py,
                                            U32 phys_idx,
                                            LLCamera& base_cam, bool pose)
{
    const F32 near_clip = 0.05f;
    const F32 far_clip  = llmax(slot.radius * 1.5f, near_clip + 0.5f);

    glm::mat4 view;
    build_face_view(slot.originAgent, face, view);
    LLVector3 face_r, face_u, face_look;
    vsm_cube_basis(face, face_r, face_u, face_look);

    // Sub-frustum for exact (px, py) tile of the 90-degree cube face ([-1, 1] split into kPagesPerFaceAxis steps)
    const F32 step = pose ? 2.f : 2.f / static_cast<F32>(kPagesPerFaceAxis);
    const F32 l = (-1.0f + static_cast<F32>(px) * step) * near_clip;
    const F32 r = (-1.0f + static_cast<F32>(px + 1u) * step) * near_clip;
    const F32 b = (-1.0f + static_cast<F32>(py) * step) * near_clip;
    const F32 t = (-1.0f + static_cast<F32>(py + 1u) * step) * near_clip;
    const glm::mat4 proj = glm::frustum(l, r, b, t, near_clip, far_clip);

    const S32 phys_x = static_cast<S32>((phys_idx & (vkstorm::slang::kVsmPoolPagesPerAxis - 1u)) * vkstorm::slang::kVsmPageSize);
    const S32 phys_y = static_cast<S32>((phys_idx / vkstorm::slang::kVsmPoolPagesPerAxis) * vkstorm::slang::kVsmPageSize);
    const S32 n = static_cast<S32>(vkstorm::slang::kVsmPageSize * (pose ? kPagesPerFaceAxis : 1u));

    glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
    LLRenderTarget::sCurFBO = mFbo;
    gGLViewport[0] = phys_x;
    gGLViewport[1] = phys_y;
    gGLViewport[2] = n;
    gGLViewport[3] = n;
    glViewport(phys_x, phys_y, n, n);
    LLRenderTarget::sCurResX = static_cast<U32>(n);
    LLRenderTarget::sCurResY = static_cast<U32>(n);
    LLLocalShadowGL::setTileOrigin(static_cast<F32>(phys_x), static_cast<F32>(phys_y));

    {
        LLGLEnable scissor(GL_SCISSOR_TEST);
        glScissor(phys_x, phys_y, n, n);
        if (!pose) // pose draws over the copied scene depths
        {
            LLGLDepthTest depth(GL_TRUE, GL_TRUE, GL_LESS);
            glClear(GL_DEPTH_BUFFER_BIT);
        }

        set_current_modelview(view);
        // Cull spatial groups & avatars with the full 90-degree cube-face frustum so rigged
        // meshes whose bounding boxes straddle a 1/4-face page edge are never falsely culled;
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
    if (!active() || LLApp::isExiting() || gCubeSnapshot)
    {
        return;
    }

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    ++mFrameCounter;
    mOverlays.clear();

    // 1. Non-blocking readback of any completed GPU page-request buffer
    for (U32 i = 0; i < kRingFrames; ++i)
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
            const U32 total_vp = static_cast<U32>(mVirtualPageReqFrame.size());
            for (U32 vp = 0; vp < total_vp; ++vp)
            {
                if (req[vp] != 0u)
                {
                    mVirtualPageReqFrame[vp] = mFrameCounter;
                    const U32 entry = mPageTableCpu[vp];
                    if (entry & vkstorm::slang::kVsmPageAllocatedBit)
                    {
                        const U32 phys = entry & vkstorm::slang::kVsmPageIndexMask;
                        if (phys < mPhysPages.size())
                        {
                            mPhysPages[phys].lastUsedFrame = mFrameCounter;
                        }
                    }
                }
            }
        }
    }

    // 2. Refresh active point-light virtual slots from gPipeline.mNearbyLights (no 16-light cap!)
    const LLVector3 cam_pos = camera.getOrigin();
    std::vector<std::pair<F32, LLDrawable*>> candidates;
    for (auto it = gPipeline.mNearbyLights.begin(); it != gPipeline.mNearbyLights.end(); ++it)
    {
        LLDrawable* d = it->drawable;
        if (!eligible_vsm_point_light(d))
        {
            continue;
        }
        const F32 dist_sq = (d->getPositionAgent() - cam_pos).magVecSquared();
        candidates.emplace_back(dist_sq, d);
    }
    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    const size_t limit = std::min<size_t>(candidates.size(), kMaxPointSlots);
    for (size_t i = 0; i < limit; ++i)
    {
        LLDrawable* d = candidates[i].second;
        LLVOVolume* vol = d->getVOVolume();
        const LLVector3 pos = d->getPositionAgent();
        const F32 rad = vol->getLightRadius();

        auto found = mDrawableToSlot.find(d);
        if (found != mDrawableToSlot.end())
        {
            PointLightSlot& s = mSlots[found->second];
            s.lastSeenFrame = mFrameCounter;
            if ((s.originAgent - pos).magVecSquared() > 1.0e-5f || std::fabs(s.radius - rad) > 0.01f)
            {
                s.originAgent = pos;
                s.radius = rad;
                const U32 base_vp = s.slotIndex * kPagesPerPoint;
                for (U32 p = 0; p < kPagesPerPoint; ++p)
                {
                    mVirtualPageDirty[base_vp + p] = 1u;
                }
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
                s.lastSeenFrame = mFrameCounter;
                s.valid = true;
                mDrawableToSlot[d] = pick;
                const U32 base_vp = pick * kPagesPerPoint;
                for (U32 p = 0; p < kPagesPerPoint; ++p)
                {
                    mVirtualPageDirty[base_vp + p] = 1u;
                }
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

        const auto& dirty_boxes = LLShadowDirtyFeed::beginFrame(gFrameCount);
        const U32 cur_shifts = LLShadowDirtyFeed::shifts();
        const bool all_dirty = LLShadowDirtyFeed::everything() || (cur_shifts != mLastDirtyShifts);
        mLastDirtyShifts = cur_shifts;

        if (all_dirty || !dirty_boxes.empty())
        {
            for (const PointLightSlot& s : mSlots)
            {
                if (!s.valid)
                {
                    continue;
                }
                bool slot_dirty = all_dirty;
                if (!slot_dirty)
                {
                    const F32 r = s.radius * 1.5f;
                    const F32 lx0 = s.originAgent.mV[VX] - r, lx1 = s.originAgent.mV[VX] + r;
                    const F32 ly0 = s.originAgent.mV[VY] - r, ly1 = s.originAgent.mV[VY] + r;
                    const F32 lz0 = s.originAgent.mV[VZ] - r, lz1 = s.originAgent.mV[VZ] + r;
                    for (const auto& db : dirty_boxes)
                    {
                        if (db.box.hi[0] >= lx0 && db.box.lo[0] <= lx1 &&
                            db.box.hi[1] >= ly0 && db.box.lo[1] <= ly1 &&
                            db.box.hi[2] >= lz0 && db.box.lo[2] <= lz1)
                        {
                            slot_dirty = true;
                            break;
                        }
                    }
                }
                if (slot_dirty)
                {
                    const U32 base_vp = s.slotIndex * kPagesPerPoint;
                    for (U32 p = 0; p < kPagesPerPoint; ++p)
                    {
                        mVirtualPageDirty[base_vp + p] = 1u;
                    }
                }
            }
        }
    }

    // A cached depth page can still contain an avatar after it leaves the
    // frustum. Keep its old coverage until that page is actually redrawn.
    constexpr U32 kReqVisibleWindowFrames = 16u;
    constexpr U8 kSelf = 1u;
    constexpr U8 kOther = 2u;
    struct Caster
    {
        llprojectorpool::Aabb box;
        U8 mask;
    };
    std::vector<Caster> casters;
    std::vector<const LLVOAvatar*> self, others;
    LLVector3 self_pos = cam_pos;
    for (LLCharacter* ch : LLCharacter::sInstances)
    {
        LLVOAvatar* av = static_cast<LLVOAvatar*>(ch);
        if (!av || av->isDead() || av->mDrawable.isNull() || av->isUIAvatar())
        {
            continue;
        }
        (av->isSelf() ? self : others).push_back(av);
        if (av->isSelf()) self_pos = av->getPositionAgent();
        Caster c{};
        c.mask = av->isSelf() ? kSelf : kOther;
        const LLVector3 pos = av->getPositionAgent();
        const bool valid_box = LLShadowDirtyFeed::extentsOf(av->mDrawable.get(), c.box);
        for (int i = 0; i < 3; ++i)
        {
            // Include the current position when animated extents lag.
            const F32 half = i == 2 ? 1.25f : 0.4f;
            const F32 lo = pos.mV[i] - half, hi = pos.mV[i] + half;
            c.box.lo[i] = valid_box ? llmin(lo, c.box.lo[i] - 0.25f) : lo;
            c.box.hi[i] = valid_box ? llmax(hi, c.box.hi[i] + 0.25f) : hi;
        }
        casters.push_back(c);
    }

    // 3. Prefer pages containing the local avatar. Age deferred work even
    // when the same light requests the same pages every frame.
    struct PageJob
    {
        U32 slotIdx;
        U32 face;
        U32 px;
        U32 py;
        U32 vp;
        bool unallocated;
        F32 camDistSq;
        U8 avatarMask;
        U32 priority;
    };
    struct Demand { U32 vp, request; bool local; F32 weight; };
    std::vector<Demand> demand;
    demand.reserve(kScenePages);
    struct PoseFace { U32 slot, face, pages; F32 weight; };
    std::vector<PoseFace> faces;
    std::vector<PageJob> jobs;
    std::vector<const Caster*> nearby;
    for (const PointLightSlot& s : mSlots)
    {
        if (!s.valid)
        {
            continue;
        }
        const F32 dist_sq = (s.originAgent - cam_pos).magVecSquared();
        const U32 base_vp = s.slotIndex * kPagesPerPoint;
        const F32 far_clip = llmax(0.55f, s.radius * 1.5f);
        // Estimate direct light at the avatar using the clustered pass radius
        // and falloff. Use emitted strength for pages with unknown receivers.
        const LLVOVolume* volume = s.drawable->getVOVolume();
        const F32 power = volume ? std::sqrt(volume->getLightLinearColor().magVecSquared()) : 0.f;
        const F32 falloff = volume ? volume->getLightFalloff(0.5f) : 0.f;
        const F32 range = std::sqrt((s.originAgent - self_pos).magVecSquared()) / far_clip;
        const F32 factor = std::clamp((1.f - range) / (1.f + falloff), 0.f, 1.f);
        const F32 contribution = power * factor * factor;
        llprojectorpool::Aabb bounds{};
        for (int i = 0; i < 3; ++i)
        {
            bounds.lo[i] = s.originAgent.mV[i] - far_clip;
            bounds.hi[i] = s.originAgent.mV[i] + far_clip;
        }
        nearby.clear();
        for (const Caster& c : casters)
        {
            if (llprojectorpool::overlaps(bounds, c.box)) nearby.push_back(&c);
        }
        for (U32 f = 0; f < kFacesPerPoint; ++f)
        {
            U32 pose_pages = 0;
            LLVector3 right, up, look;
            vsm_cube_basis(f, right, up, look);
            for (U32 py = 0; py < kPagesPerFaceAxis; ++py)
            {
                for (U32 px = 0; px < kPagesPerFaceAxis; ++px)
                {
                    const U32 vp = base_vp + f * kPagesPerFace + py * kPagesPerFaceAxis + px;
                    const U32 request = mVirtualPageReqFrame[vp];
                    if (!request || mFrameCounter - request > kReqVisibleWindowFrames)
                    {
                        mPageWaitFrames[vp] = 0u;
                        continue;
                    }
                    const U32 entry = mPageTableCpu[vp];
                    const bool allocated = (entry & vkstorm::slang::kVsmPageAllocatedBit) != 0u;
                    const PhysicalPage* old = allocated ? &mPhysPages[entry & vkstorm::slang::kVsmPageIndexMask] : nullptr;
                    U8 mask = 0;
                    if (!nearby.empty())
                    {
                        constexpr F32 step = 2.f / kPagesPerFaceAxis;
                        const F32 x = -1.f + px * step, y = -1.f + py * step;
                        const auto frustum = llprojectorpool::makeFrustumPyramid(s.originAgent.mV, look.mV, right.mV,
                            up.mV, x, x + step, y, y + step, 0.05f, far_clip);
                        for (const Caster* c : nearby)
                        {
                            if (llprojectorpool::intersects(frustum, c->box)) mask |= c->mask;
                            if (mask == (kSelf | kOther)) break;
                        }
                    }
                    if (mask & kSelf) pose_pages |= 1u << (py * kPagesPerFaceAxis + px);
                    const bool local = (mask & kSelf) && contribution > 0.f;
                    const F32 weight = local ? contribution : power;
                    demand.push_back({ vp, request, local, weight * (allocated ? 1.1f : 1.f) });
                    const U8 affected = (mask & kOther) | (old ? old->avatarMask : 0);
                    if (!allocated || mVirtualPageDirty[vp] || affected)
                    {
                        const U32 age = mPageWaitFrames[vp]++;
                        const U32 priority = age + ((mask & kSelf) ? 4u : 0u) + (!allocated ? 2u : 0u)
                                           + (request == mFrameCounter ? 2u : 0u);
                        jobs.push_back({ s.slotIndex, f, px, py, vp, !allocated, dist_sq, static_cast<U8>(mask & kOther), priority });
                    }
                }
            }
            if (pose_pages)
            {
                faces.push_back({ s.slotIndex, f, pose_pages, contribution });
            }
        }
    }

    if (jobs.empty() && faces.empty())
    {
        return;
    }

    // Separate residency from the draw queue. A requested clean page also
    // needs protection. Equal readback timestamps otherwise recycle the same
    // physical slot repeatedly, even within a single frame.
    std::vector<U8> admitted(mPageTableCpu.size(), 0u);
    if (demand.size() > kScenePages)
    {
        std::nth_element(demand.begin(), demand.begin() + kScenePages, demand.end(),
            [](const Demand& a, const Demand& b) {
                if (a.request != b.request) return a.request > b.request;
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
    LLPipeline::sLocalShadowAvatars = &others;
    const F64 start_sec = LLTimer::getTotalSeconds();
    U32 rendered = 0;
    for (const PageJob& job : jobs)
    {
        const U32 max_pages = job.unallocated ? 32u : kMaxPagesPerFrame;
        const F32 budget_ms = job.unallocated ? 6.0f : kPageBudgetMs;
        if (rendered >= max_pages)
        {
            break;
        }
        if (rendered > 0u && (LLTimer::getTotalSeconds() - start_sec) * 1000.0 >= budget_ms)
        {
            break;
        }
        S32 phys = -1;
        if (mPageTableCpu[job.vp] & vkstorm::slang::kVsmPageAllocatedBit)
        {
            phys = static_cast<S32>(mPageTableCpu[job.vp] & vkstorm::slang::kVsmPageIndexMask);
        }
        else
        {
            phys = allocatePhysicalPage(static_cast<S32>(job.vp), admitted);
        }
        if (phys < 0)
        {
            break;
        }
        renderVirtualPage(mSlots[job.slotIdx], job.face, job.px, job.py, static_cast<U32>(phys), camera);
        mPhysPages[static_cast<U32>(phys)].avatarMask = job.avatarMask;
        mPageWaitFrames[job.vp] = 0u;
        mPhysPages[static_cast<U32>(phys)].lastUsedFrame = mFrameCounter;
        mVirtualPageDirty[job.vp] = 0u;
        ++rendered;
    }

    // Only the local avatar is time-critical. One avatar-only draw covers
    // all requested pages of a face, even when static jobs hit their budget.
    // Copy after allocations so a page evicted this frame cannot be reused.
    LLPipeline::sLocalShadowAvatars = &self;
    std::sort(faces.begin(), faces.end(), [](const PoseFace& a, const PoseFace& b) {
        if (a.weight != b.weight) return a.weight > b.weight;
        if (a.slot != b.slot) return a.slot < b.slot;
        return a.face < b.face;
    });
    constexpr U32 stride = vkstorm::slang::kVsmPoolPagesPerAxis;
    constexpr U32 size = vkstorm::slang::kVsmPageSize;
    U32 used = 0;
    for (const PoseFace& face : faces)
    {
        if (used == kFaceSlots) break;
        const U32 first = kScenePages + used * kPagesPerFaceAxis;
        const U32 base = face.slot * kPagesPerPoint + face.face * kPagesPerFace;
        const auto before = mOverlays.size();
        for (U32 page = 0; page < kPagesPerFace; ++page)
        {
            if (!(face.pages & (1u << page))) continue;
            const U32 entry = mPageTableCpu[base + page];
            if (!(entry & vkstorm::slang::kVsmPageAllocatedBit)) continue;
            const U32 src = entry & vkstorm::slang::kVsmPageIndexMask;
            const U32 dst = first + page % kPagesPerFaceAxis + page / kPagesPerFaceAxis * stride;
            glCopyImageSubData(mAtlasTex, GL_TEXTURE_2D, 0, (src % stride) * size, (src / stride) * size, 0,
                               mAtlasTex, GL_TEXTURE_2D, 0, (dst % stride) * size, (dst / stride) * size, 0, size, size, 1);
            mOverlays.push_back({ base + page, entry, vkstorm::slang::kVsmPageAllocatedBit | dst });
        }
        if (before == mOverlays.size()) continue;
        renderVirtualPage(mSlots[face.slot], face.face, 0, 0, first, camera, true);
        ++used;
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
    if (mLightingFences[slot])
    {
        glClientWaitSync(mLightingFences[slot], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ULL);
        glDeleteSync(mLightingFences[slot]);
        mLightingFences[slot] = nullptr;
    }

    const glm::mat4 inv_view = glm::inverse(view_mat);
    vkstorm::slang::VsmLightMeta* meta_dst =
        reinterpret_cast<vkstorm::slang::VsmLightMeta*>(mLightMetaMapped + slot * mLightMetaStride);
    std::memset(meta_dst, 0, sizeof(vkstorm::slang::VsmLightMeta) * vkstorm::slang::kVsmMaxViews);

    const F32 near_clip = 0.05f;
    const F32 virt_res  = static_cast<F32>(kPagesPerFaceAxis * vkstorm::slang::kVsmPageSize);

    for (const PointLightSlot& s : mSlots)
    {
        if (!s.valid)
        {
            continue;
        }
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
            m.clipParams[3] = llclamp(far_clip / (virt_res * 1.25f), 0.006f, 0.025f);
            m.pageTableBase = s.slotIndex * kPagesPerPoint + f * kPagesPerFace;
            m.pagesPerAxis  = kPagesPerFaceAxis;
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
    if (!active() || !gbuf || vp_w <= 0 || vp_h <= 0)
    {
        return;
    }

    // Clear GPU request mask to 0 and synchronize before compute shader InterlockedOr writes
    const U32 zero = 0u;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, mPageReqSSBO);
    glClearBufferData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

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
        glBindBuffer(GL_COPY_READ_BUFFER, mPageReqSSBO);
        glBindBuffer(GL_COPY_WRITE_BUFFER, mReadbackBuf);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER,
                            0, rb * mReadbackStride,
                            static_cast<GLsizeiptr>(sizeof(U32) * vkstorm::slang::kVsmMaxVirtualPages));
        glBindBuffer(GL_COPY_READ_BUFFER, 0);
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
        mReadbackFences[rb] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        mReadbackWrite = (rb + 1u) % kRingFrames;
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
