/**
 * @file llprojectorshadows.cpp
 * @brief The projector shadow pool (Stochastic shadow method): one depth tile per projector, in two shared atlases
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Vulkanstorm Viewer Source Code
 * Copyright (C) 2026, Anne Skydancer
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, version 3 of the License or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See LICENSE and
 * NOTICE.md in the source tree.
 */

#include "llviewerprecompiledheaders.h"

#include "llprojectorshadows.h"
#include "llpointshadowgrid.h"
#include "llprojectorgrid.h"
#include "llshadowpages.h"
#include "llshadowreuse.h"
#include "llshadowmotion.h"
#include "llprojectorgroup.h"
#include "render_extract/lighting.h"
#include "render_extract/schedule_trace.h"
#include "render_extract/rigged_probe.h"

#include "llshadowdirtyfeed.h"
#include "lllocalshadows.h"

#include "llagent.h"
#include "llapp.h"
#include "llspatialpartition.h"
#include "llframetimer.h"
#include "lldrawable.h"
#include "llglslshader.h"
#include "llrendertarget.h"
#include "llshadermgr.h"
#include "llshadowmethod.h"
#include "llshadowview.h"
#include "llstochastichistory.h"
#include "llthread.h"
#include "lltimer.h"
#include "llviewercamera.h"
#include "llviewershadermgr.h"
#include "llviewerobjectlist.h"
#include "llviewerregion.h"
#include "llvoavatar.h"
#include "llavatarpresentation.h"
#include "llviewercontrol.h"
#include "llvotree.h"
#include "llvovolume.h"
#include "pipeline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include "render_extract/avatar_session.h"
#include "llcompositepass.h"
#include "llproxypass.h"
#include "llwindowframebuffer.h"
#include "render_extract/m5_display.h"

bool llproxy::enabled()
{
#if LL_WINDOWS
    if (!on_main_thread() || gGLManager.mGLVersion<4.59f || !gDirUtilp) return false;
    const auto& file = gDirUtilp->getExecutableFilename();
    return file=="vulkanstorm-proxy.exe" || file=="vulkanstorm-grid.exe" || file=="vulkanstorm-resident.exe" ||
           render_extract::m5::selected();
#else
    return false;
#endif
}

void llproxy::restore()
{
    if (llproxy::enabled()) llproxy::pass.restore();
}

extern bool gCubeSnapshot; // a reflection probe render (pipeline.cpp)

using namespace llprojectorpool;

// The display thread owns the pool and these timestamp names. No fences,
// per-draw queries, or reads of unready results on the ordinary path.
void llshadowcost::Meter::collect(Slot& slot)
{
    if (!slot.pending) return;
    GLuint64 ready = 0;
    glGetQueryObjectui64v(slot.id[Stages], GL_QUERY_RESULT_AVAILABLE, &ready);
    if (!ready) return;
    std::array<uint64_t,Stages+1> values{};
    for (unsigned j=0; j<=Stages; ++j)
    {
        GLuint64 t = 0;
        glGetQueryObjectui64v(slot.id[j], GL_QUERY_RESULT, &t);
        values[j] = t;
    }
    totals.timing(values);
    slot.pending = false;
}

void llshadowcost::Meter::start()
{
    ++totals.frames;
    auto& slot = ring[cursor];
    collect(slot);
    if (slot.pending) { ++totals.missed; return; }
    if (!slot.id[0]) glGenQueries(Stages+1,slot.id);
    if (!slot.id[0]) { ++totals.missed; return; }
    glQueryCounter(slot.id[0],GL_TIMESTAMP);
    started = true;
}

void llshadowcost::Meter::stamp(Stage stage)
{
    if (started)
    {
        auto& slot = ring[cursor];
        glQueryCounter(slot.id[stage+1],GL_TIMESTAMP);
        if (stage==Pose)
        {
            slot.pending = true;
            started = false;
            cursor = (cursor+1)%unsigned(ring.size());
        }
    }
    if (stage==Pose && totals.frames>=64) flush(false);
}

void llshadowcost::Meter::flush(bool release)
{
    for (auto& slot:ring)
    {
        collect(slot);
        if (slot.pending) ++totals.missed;
        if (release || slot.pending)
        {
            if (slot.id[0]) glDeleteQueries(Stages+1,slot.id);
            slot = {};
        }
    }
    if (totals.frames) LL_INFOS("ProjectorShadows") << totals.line() << LL_ENDL;
    totals = {};
    cursor = 0;
    started = false;
}

namespace render_extract
{
// The viewer and the GL fixture use the same context-local readback implementation.
static thread_local AvatarSession avatar;

void beginAvatarLights(int width, int height, const float* view, unsigned texture)
{
    avatar.lights(width, height, view, texture);
}

void endAvatarLights(unsigned texture)
{
    avatar.finish(texture);
}

void drainAvatarLights()
{
    avatar.drain(true);
    avatar.full.drain(true);
}

void finishWholeAvatar(unsigned texture)
{
    unsigned display=0;
    auto* out=wholeTrace(display);
    if (!out || !avatar.whole || !avatar.complete || display!=avatar.display) return;
    avatar.complete=false;
    avatar.header.opaque=wholeOpaqueDraws();
    avatar.header.alpha=wholeAlphaDraws();
    avatar.full.submit(*out,avatar.header,texture,wholeSceneDepth(),wholeOpaqueDepth(),wholeAlphaCoverage());
    avatar.compareLamps.clear();
}

void compareAvatarLight(const LLDrawable* lamp, LLGLSLShader& shader,
                        void (*draw)(void*), void* context)
{
    if (avatar.whole && avatar.collecting && avatar.compareLamps.count(lamp))
    {
        const int unit=shader.getTextureChannel(LLShaderMgr::PROJ_SHADOW_ATLAS);
        if (avatar.full.compare(unit,avatar.live,avatar.gpu.atlas,[&] {draw(context);}))
            ++avatar.header.measured;
        else ++avatar.header.skipped;
        return;
    }
    if (!avatar.reading) return;
    for (int i = 0; i < avatar.count; ++i)
    {
        auto& t = avatar.tests[i];
        if (t.drawable == lamp && t.consumed && !t.measured)
        {
            const int unit = shader.getTextureChannel(LLShaderMgr::PROJ_SHADOW_ATLAS);
            t.measured = avatar.gpu.compare(i, unit, avatar.live, avatar.fixed, [&] { draw(context); });
            return;
        }
    }
}
}

namespace
{
    constexpr U32 kTierSmall = kAtlasSmall; // the smallest atlas: the floor of the step-down on a failed allocation

    // What the pool uses of a spotlight, read once per use from the drawable (the geometry setupSpotLight and the Legacy
    // slot renders also use): the origin of the light's frustum, which has the prim's face as its near plane.
    struct SpotGeom
    {
        LLVector3 origin;   // agent space
        LLQuaternion rot;
        LLVector3 scale;
        F32 fov = 0.f;
        F32 radius = 0.f;
        F32 dist = 0.f;     // origin to the near plane
        bool isPoint = false;
    };

    bool read_spot(LLDrawable* drawable, SpotGeom& g)
    {
        LLVOVolume* volume = drawable ? drawable->getVOVolume() : nullptr;
        if (!volume)
        {
            return false;
        }
        g.radius = volume->getLightRadius();
        g.scale = volume->getScale();
        if (!(g.radius > 0.f) || !std::isfinite(g.radius) ||
            !(g.scale.mV[VX] > 0.f) || !(g.scale.mV[VY] > 0.f) || !(g.scale.mV[VZ] > 0.f) ||
            !std::isfinite(g.scale.mV[VX]) || !std::isfinite(g.scale.mV[VY]) || !std::isfinite(g.scale.mV[VZ]))
        {
            return false;
        }
        if (!volume->isLightSpotlight())
        {
            // Omnidirectional point light (6-face world-aligned cubemap centered on the bulb)
            g.isPoint = true;
            g.origin = drawable->getPositionAgent();
            g.rot = LLQuaternion::DEFAULT;
            g.fov = F_PI;
            g.dist = 0.f;
            return true;
        }
        g.isPoint = false;
        g.fov = volume->getSpotLightParams().mV[0];
        g.rot = volume->getRenderRotation();
        if (!(g.fov > 0.f && g.fov < 3.1f))
        {
            return false;
        }
        LLVector3 at_axis(0.f, 0.f, -g.scale.mV[VZ] * 0.5f);
        at_axis *= g.rot;
        const LLVector3 np = drawable->getPositionAgent() + at_axis;
        at_axis.normVec();
        g.dist = (g.scale.mV[VY] * 0.5f) / tanf(g.fov * 0.5f);
        g.origin = np - at_axis * g.dist;
        return true;
    }

    // Both sides use exactly the same frustum. The lookup cancels translations
    // in eye space before multiplying by this perspective matrix.
    glm::mat4 spot_projection(const SpotGeom& g, F32 far_clip)
    {
        return glm::perspective(g.fov, g.scale.mV[VX] / g.scale.mV[VY], g.dist + 0.01f, far_clip);
    }

    void spot_matrices(const SpotGeom& g, glm::mat4& view, glm::mat4& proj, F32& far_clip)
    {
        LLMatrix4 mat(g.rot, LLVector4(g.origin, 1.f));
        view = glm::inverse(glm::make_mat4((F32*)mat.mMatrix));
        far_clip = g.dist + g.radius * 1.5f;
        proj = spot_projection(g, far_clip);
    }

    // Cube-face basis vectors in lamp-local space (right-handed OpenGL camera: right x up = -look)
    // Face 0 (-Z front), Face 1 (+X right), Face 2 (-X left), Face 3 (+Y up), Face 4 (-Y down), Face 5 (+Z back)
    void cube_face_basis(int face, LLVector3& right, LLVector3& up, LLVector3& look)
    {
        switch (face)
        {
        case 1: right.set(0.f, 0.f, 1.f);  up.set(0.f, 1.f, 0.f);  look.set(1.f, 0.f, 0.f);  break;
        case 2: right.set(0.f, 0.f, -1.f); up.set(0.f, 1.f, 0.f);  look.set(-1.f, 0.f, 0.f); break;
        case 3: right.set(1.f, 0.f, 0.f);  up.set(0.f, 0.f, 1.f);  look.set(0.f, 1.f, 0.f);  break;
        case 4: right.set(1.f, 0.f, 0.f);  up.set(0.f, 0.f, -1.f); look.set(0.f, -1.f, 0.f); break;
        case 5: right.set(-1.f, 0.f, 0.f); up.set(0.f, 1.f, 0.f);  look.set(0.f, 0.f, 1.f);  break;
        default: right.set(1.f, 0.f, 0.f); up.set(0.f, 1.f, 0.f);  look.set(0.f, 0.f, -1.f); break;
        }
    }

    F32 cube_near_clip(const SpotGeom& g)
    {
        if (g.isPoint)
        {
            // LLPipeline::stateSort() already excludes RenderSpotLight itself, so keep a small fixed
            // near plane independent of prim scale to avoid clipping nearby ceilings or walls.
            return 0.05f;
        }
        return llmax(0.05f, g.dist + 0.01f);
    }

    // View and projection matrices for one 90-degree cube face of a wide projector (FOV > ~93 deg),
    // widened symmetrically by `guard` texels so PCF taps across face seams read seamlessly into the guard band.
    void cube_face_matrices(const SpotGeom& g, int face, U32 nc, U32 guard, glm::mat4& view, glm::mat4& proj, F32& far_clip)
    {
        LLVector3 right, up, look;
        cube_face_basis(face, right, up, look);
        right *= g.rot;
        up *= g.rot;
        look *= g.rot;

        const glm::vec3 eye(g.origin.mV[VX], g.origin.mV[VY], g.origin.mV[VZ]);
        const glm::vec3 r(right.mV[VX], right.mV[VY], right.mV[VZ]);
        const glm::vec3 u(up.mV[VX], up.mV[VY], up.mV[VZ]);
        const glm::vec3 z(-look.mV[VX], -look.mV[VY], -look.mV[VZ]); // OpenGL camera +Z = -look

        view = glm::mat4(1.0f);
        view[0][0] = r.x; view[1][0] = r.y; view[2][0] = r.z; view[3][0] = -glm::dot(r, eye);
        view[0][1] = u.x; view[1][1] = u.y; view[2][1] = u.z; view[3][1] = -glm::dot(u, eye);
        view[0][2] = z.x; view[1][2] = z.y; view[2][2] = z.z; view[3][2] = -glm::dot(z, eye);

        const F32 near_clip = cube_near_clip(g);
        far_clip = g.dist + g.radius * 1.5f;
        const U32 ni = cellInterior(nc, guard);
        const F32 t_guard = (F32)nc / (F32)llmax(ni, 1u);
        proj = glm::frustum(-near_clip * t_guard, near_clip * t_guard, -near_clip * t_guard, near_clip * t_guard, near_clip, far_clip);
    }

    // the cells of a lamp: 1x1 for narrow projectors (tan <= 1.05, ~93 deg), or cube-face mode (gu = face_count <= 5, gv = 1)
    // for wide projectors so FOVs up to 177 deg never blow up tan(fov/2) or consume 16 atlas tiles.
    CellGrid spot_grid(const SpotGeom& g)
    {
        CellGrid cg;
        if (g.isPoint)
        {
            // Omnidirectional point light: all 6 cube faces (-Z, +X, -X, +Y, -Y, +Z)
            cg.gu = 6;
            cg.gv = 1;
            return cg;
        }
        const double ty = std::tan(0.5 * double(g.fov));
        const double tx = ty * double(g.scale.mV[VX] / g.scale.mV[VY]);
        if (tx <= 1.05 && ty <= 1.05)
        {
            cg.gu = 1;
            cg.gv = 1;
            return cg;
        }
        cg.gu = 5;
        cg.gv = 1;
        return cg;
    }

    bool cube_face_needed(const SpotGeom& g, int face)
    {
        if (g.isPoint) return face >= 0 && face < 6;
        if (face == 0) return true;
        if (face >= 5) return false;
        const double ty = std::tan(0.5 * double(g.fov));
        const double tx = ty * double(g.scale.mV[VX] / g.scale.mV[VY]);
        // stCubeFacePick() selects side faces whenever |x| > -z or |y| > -z (tan > 1.0)
        if (face == 1 || face == 2) return tx > 1.0;
        return ty > 1.0;
    }

    // Eligibility for a shadow-casting point light (bright room-sized bulbs only; skips tiny fairy lights/attachments)
    bool eligible_point(LLDrawable* drawable)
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
        if (volume->getLightRadius() < 2.5f || volume->getLightLinearColor().magVecSquared() < 0.02f)
        {
            return false;
        }
        if (volume->isAttachment() || volume->isHUDAttachment() || volume->getAvatar() != nullptr)
        {
            return false;
        }
        SpotGeom g;
        return read_spot(drawable, g);
    }

    // a projector the pool shadows: a spotlight with a radius and a colour, on a prim that is not worn (D11)
    bool eligible(LLDrawable* drawable)
    {
        if (!drawable || drawable->isDead())
        {
            return false;
        }
        LLVOVolume* volume = drawable->getVOVolume();
        if (!volume || volume->isDead() || !volume->isLightSpotlight())
        {
            return false;
        }
        if (!(volume->getLightRadius() > 0.f) || volume->getLightLinearColor().magVecSquared() < 0.001f)
        {
            return false; // the draw loop skips a black light
        }
        if (volume->isAttachment() || volume->isHUDAttachment() || volume->getAvatar() != nullptr)
        {
            return false;
        }
        // the geometry renderTile needs: a light read_spot rejects would stay never drawn for good
        SpotGeom g;
        return read_spot(drawable, g);
    }

    F32 camera_distance(LLDrawable* drawable, const LLVector3& cam_pos, F32 radius)
    {
        return llmax(0.f, (drawable->getPositionAgent() - cam_pos).length() - radius);
    }
}

LLProjectorShadows::LLProjectorShadows()
{
}

LLProjectorShadows::~LLProjectorShadows()
{
    // no GL here (the pipeline is a global that outlives the context): release() runs first
    llassert(mAtlasS == 0 && mAtlasL == 0 && mFboS == 0 && mFboL == 0);
}

// static
bool LLProjectorShadows::wanted()
{
    return LLPipeline::RenderShadowMethod == LLShadowMethod::STOCHASTIC && LLPipeline::RenderShadowDetail > 1;
}

bool LLProjectorShadows::allocateAtlases(U32 size)
{
    while (glGetError() != GL_NO_ERROR) {}
    if (mPages && !mPages->allocate(mAtlasS,mAtlasL,mTransAtlasS,mTransAtlasL))
    {
        freeAtlases();
        return false;
    }
    // D32F, counted in the viewer's texture memory at the real size (4 bytes a texel), NEAREST, no mips (newTexture2D)
    if (!mPages)
    {
        mAtlasS = LLStochasticEngine::newTexture2D(GL_DEPTH_COMPONENT32F, size, size, GL_R32F, nullptr, GL_DEPTH_COMPONENT, GL_FLOAT);
        mAtlasL = mAtlasS ? LLStochasticEngine::newTexture2D(GL_DEPTH_COMPONENT32F, size, size, GL_R32F, nullptr, GL_DEPTH_COMPONENT, GL_FLOAT) : 0;
    }
    if (!mAtlasS || !mAtlasL)
    {
        freeAtlases();
        return false;
    }
    // depth as it is: the lookup compares each gathered texel against its own reference (no hardware compare), clamped at the edge
    for (U32 tex : { mAtlasS, mAtlasL })
    {
        gGL.getTexUnit(0)->bindManual(LLTexUnit::TT_TEXTURE, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    }

    // Paired RGBA16 Beer-Lambert transmittance atlases (RGB transmittance, A min blocker depth), matching sun cascades 0-1.
    // Gracefully falls back to depth-only if allocation fails on low-VRAM GPUs.
    if (!mPages)
    {
        mTransAtlasS = LLStochasticEngine::newTexture2D(GL_RGBA16, size, size, GL_RGBA16, nullptr, GL_RGBA, GL_UNSIGNED_SHORT);
        mTransAtlasL = mTransAtlasS ? LLStochasticEngine::newTexture2D(GL_RGBA16, size, size, GL_RGBA16, nullptr, GL_RGBA, GL_UNSIGNED_SHORT) : 0;
    }
    if (mTransAtlasS && !mTransAtlasL)
    {
        LLStochasticEngine::deleteTexture(mTransAtlasS);
    }
    if (mTransAtlasS && mTransAtlasL)
    {
        for (U32 tex : { mTransAtlasS, mTransAtlasL })
        {
            gGL.getTexUnit(0)->bindManual(LLTexUnit::TT_TEXTURE, tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
    }
    gGL.getTexUnit(0)->unbind(LLTexUnit::TT_TEXTURE);

    // Both FBOs support the dense repacker. A single-backed virtual
    // face is drawn directly into L, the existing lighting source.
    const U32 saved_fbo = LLRenderTarget::sCurFBO;
    U32* fbos[2] = { &mFboS, &mFboL };
    const U32 texs[2] = { mAtlasS, mAtlasL };
    const U32 trans_texs[2] = { mTransAtlasS, mTransAtlasL };
    bool ok = true;
    for (int i = 0; i < 2; ++i)
    {
        glGenFramebuffers(1, fbos[i]);
        glBindFramebuffer(GL_FRAMEBUFFER, *fbos[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, texs[i], 0);
        if (trans_texs[i])
        {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, trans_texs[i], 0);
            glDrawBuffer(GL_COLOR_ATTACHMENT0);
            glReadBuffer(GL_COLOR_ATTACHMENT0);
        }
        else
        {
            glDrawBuffer(GL_NONE);
            glReadBuffer(GL_NONE);
        }
        ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, saved_fbo);
    const GLenum error = glGetError();
    if (!ok || error != GL_NO_ERROR)
    {
        LL_WARNS("ProjectorShadows") << "projector shadow atlas " << size << "x" << size << " could not be set up (framebuffer "
                                     << (ok ? "complete" : "incomplete") << ", GL error " << error << ")" << LL_ENDL;
        while (glGetError() != GL_NO_ERROR) {}
        freeAtlases();
        return false;
    }
    mAtlasSize = size;
    mBuddy.reset(size);
    mLevel.reset();
    mReceiverFloor = 0;
    return true;
}

void LLProjectorShadows::freeAtlases()
{
    if (llproxy::enabled()) llproxy::pass.release();
    llcomposite::pass.release();
    mWork.flush(true);
    if (llshadowadmission::policy(gGLManager.mGLVersion).currentPose) render_extract::releaseOverlayTimers();
    render_extract::avatar.release();
    // a framebuffer that is the current one must not stay so (LLRenderTarget::release does the same)
    for (U32* fbo : { &mFboS, &mFboL })
    {
        if (*fbo)
        {
            if (LLRenderTarget::sCurFBO == *fbo)
            {
                glBindFramebuffer(GL_FRAMEBUFFER, llrender::windowFramebuffer);
                LLRenderTarget::sCurFBO = llrender::windowFramebuffer;
            }
            glDeleteFramebuffers(1, fbo);
            *fbo = 0;
        }
    }
    // deleteTexture unbinds the name from every texture unit first
    LLStochasticEngine::deleteTexture(mAtlasS);
    LLStochasticEngine::deleteTexture(mAtlasL);
    LLStochasticEngine::deleteTexture(mTransAtlasS);
    LLStochasticEngine::deleteTexture(mTransAtlasL);
    mPages.reset();
    mAtlasSize = 0;
}

bool LLProjectorShadows::ensureAllocated()
{
    if (!on_main_thread() || LLApp::isExiting())
    {
        return active();
    }
    if (!wanted())
    {
        return false;
    }
    if (active())
    {
        return true;
    }
    // one tier by video memory (2048 below 3 GB, 4096, 8192 from about 12 GB of dedicated memory, within GL_MAX_TEXTURE_SIZE); a
    // failed allocation tries the one below, and the smallest failing leaves the lights without a tile (never another method).
    // The driver reports its dedicated memory (NVX_gpu_memory_info, WGL_AMD_gpu_association) or the viewer falls back to the DXGI
    // budget, which on shared-memory graphics is system RAM: only the first counts for 8192 (llwindowwin32.cpp skips the DXGI
    // raise in the same case).
    const bool dedicated_vram = gGLManager.mHasNVXGpuMemoryInfo || gGLManager.mHasAMDAssociations;
    U32 size = atlasTier(gGLManager.mVRAM, (U32)llmax(gGLManager.mGLMaxTextureSize, 0), dedicated_vram);
    const U32 chosen = size;
    for (; size >= kTierSmall; size >>= 1)
    {
        if (llshadowadmission::policy(gGLManager.mGLVersion).currentPose)
        {
            const bool single = llproxy::enabled() && (gDirUtilp->getExecutableFilename()=="vulkanstorm-resident.exe" ||
                                                      render_extract::m5::selected());
            mPages = LLShadowPages::create(size,single);
        }
        // A sparse allocation or FBO failure first retries a conventional
        // atlas of the same size. freeAtlases() clears the ownership mode.
        const bool sparse = mPages && allocateAtlases(size);
        if (sparse || allocateAtlases(size))
        {
            mAllocFailed = false;
            LLShadowDirtyFeed::setTracking(LLShadowDirtyFeed::Owner::Projectors, true, sparse);
            // every record starts again: a tile has to be drawn into the new atlas
            for (auto& entry : mRecords)
            {
                Record& rec = entry.second;
                rec.placed = false;
                rec.drawnFrame = 0;
                rec.drawn.valid = false;
                rec.drawn.width = 0;
                rec.pending = false;
                rec.lowres = false;
                rec.avatarInLayer = false;
                rec.layerRectValid = false;
            }
            LL_INFOS("ProjectorShadows") << "Local shadow policy "
                                         << (llshadowadmission::policy(gGLManager.mGLVersion).currentPose
                                             ? "current pose, all casters, grouped by lamp" : "legacy, below GL 4.6") << LL_ENDL;
            if (llshadowadmission::policy(gGLManager.mGLVersion).currentPose)
            {
                if (llproxy::enabled())
                {
                    if (!llproxy::pass.startup())
                    {
                        LL_WARNS_ONCE("ProjectorShadows") << "ProxyCasterV1 device or coverage check failed" << LL_ENDL;
                        freeAtlases();
                        return false;
                    }
                    LL_INFOS("ProjectorShadows") << "ProxyCasterV1 ready 512x512 samples=8 reads=4" << LL_ENDL;
                }
                LL_INFOS("ProjectorShadows") << "Whole avatar shadow detail enabled, maximum 512 floor" << LL_ENDL;
                LL_INFOS("ProjectorShadows") << "Wide projector pose completion enabled" << LL_ENDL;
                if (mPages)
                {
                    if (!llproxy::enabled())
                    {
                        LL_INFOS("ProjectorShadows") << "Avatar shadow reuse enabled, current pose, "
                            << llshadowranges::block/3 << " triangles per range" << LL_ENDL;
                        render_extract::checkRiggedUpload();
                    }
                    LL_INFOS("ProjectorShadows") << "Fixed shadow motion validation enabled" << LL_ENDL;
                    if (llcomposite::enabled())
                        LL_INFOS("ProjectorShadows") << "Shadow demand enabled, guarded current pose" << LL_ENDL;
                    LL_INFOS("ProjectorShadows") << "Virtual shadow pages enabled, 512 interior, atlas " << mPages->side
                        << ", slots " << mPages->blocks.size()*llshadowpages::slots << LL_ENDL;
                    if (mPages->single())
                        LL_INFOS("ProjectorShadows") << "ResidentPagesV1 direct depth+tint base=" << mPages->base
                            << " slab=" << llshadowpages::slab << " maxSlabs=" << mPages->blocks.size()
                            << " baseBytes=" << mPages->committedBytes() << LL_ENDL;
                }
                else
                    LL_WARNS_ONCE("ProjectorShadows") << "Sparse shadow storage unavailable, scalable dense coverage" << LL_ENDL;
            }
            LL_INFOS("ProjectorShadows") << "projector shadow pool: two " << size << "x" << size << " depth atlases ("
                                         << (atlasBytes(size) >> 20) << " MiB), tier " << chosen << " chosen for " << gGLManager.mVRAM
                                         << " MB of video memory (" << (dedicated_vram ? "dedicated" : "not known to be dedicated")
                                         << "), GL_MAX_TEXTURE_SIZE " << gGLManager.mGLMaxTextureSize << LL_ENDL;
            return true;
        }
        if (!mAllocFailed)
        {
            LL_WARNS("ProjectorShadows") << "projector shadow atlases of " << size << "x" << size << " could not be allocated" << LL_ENDL;
        }
    }
    if (!mAllocFailed)
    {
        LL_WARNS("ProjectorShadows") << "projector shadow pool unavailable: the projectors are lit without shadows; the method stays selected and "
                                        "the allocation is tried again" << LL_ENDL;
    }
    // the retry backs off: 5 s, 10 s, ... up to 60 s
    mAllocBackoff = mAllocFailed ? llmin(mAllocBackoff * 2.0, 60.0) : 5.0;
    mAllocFailed = true;
    mNextAllocTry = LLTimer::getTotalSeconds() + mAllocBackoff;
    return false;
}

void LLProjectorShadows::release()
{
    if (!on_main_thread())
    {
        llassert(false);
        return;
    }
    // order: the framebuffers, the textures, then every tile and record (the LOD pins of later stages are released with them)
    LLShadowDirtyFeed::setTracking(LLShadowDirtyFeed::Owner::Projectors, false); // the hooks stop recording (and the pending boxes go)
    freeAtlases();
    clear(); // the records hold drawables: dropped with the tiles (a later allocation starts from the light set)
    mBuddy.reset(kTierSmall);
    mLevel.reset();
    mAllocFailed = false;
    mTileRenders = 0;
    mRepacks = 0;
    mResizes = 0;
    mResizeRepacks = 0;
    mResizeDeferred = 0;
    mStaticRenders = 0;
    mDynamicRenders = 0;
    mLayerRenders = 0;
    mDirtyRenders = 0;
    mDirtyAgeMsMax = 0.f;
    mCauses = CauseCounts();
}

void LLProjectorShadows::clear()
{
    // every tile gives its LOD pins back (the books and the counters on the volumes)
    std::vector<U32> keys;
    for (const auto& entry : mRecords)
    {
        keys.push_back(entry.first);
    }
    for (U32 key : keys)
    {
        unpinTile(key);
    }
    if (mPages)
    {
        // clear() can drop the world without releasing the GL context.
        // Return CPU ownership now, trim empty slabs on the next update.
        for (auto& block : mPages->blocks) block.used = 0;
        mBuddy.reset(mAtlasSize);
    }
    mRecords.clear();
    mKeyOf.clear();
    mLightsWithoutTile = 0;
}

void LLProjectorShadows::forget(const LLDrawable* drawable)
{
    if (!drawable || !on_main_thread())
    {
        return;
    }
    forgetPinned(drawable);
    auto key = mKeyOf.find(drawable);
    if (key == mKeyOf.end())
    {
        return;
    }
    dropLamp(key->second, drawable);
}

// one tile goes (its rect is freed, its LOD pins are given back); the lamp's entry in mKeyOf is dropLamp's
void LLProjectorShadows::dropRecord(std::map<U32, Record>::iterator it)
{
    Record& rec = it->second;
    if (rec.placed && active())
    {
        if (mPages && mPages->outside(rec.rect)) mPages->give(rec.rect);
        else mBuddy.free(rec.rect);
    }
    unpinTile(rec.key);
    mRecords.erase(it);
}

// every tile of a lamp (its one tile, or its cells) and its entry in mKeyOf
void LLProjectorShadows::dropLamp(U32 lamp, const LLDrawable* drawable)
{
    for (U32 cell = 0; cell < kMaxCells; ++cell)
    {
        auto it = mRecords.find((lamp << 4) | cell);
        if (it != mRecords.end())
        {
            dropRecord(it);
        }
    }
    mKeyOf.erase(drawable);
}

// Point faces get a fresh grid on growth and shrink. In the proxy viewer
// a projector can retain a complete smaller footprint without resampling.
// Allocation failure leaves the old slot intact for relayout.
bool LLProjectorShadows::resizeInPlace(Record& rec, U32 want)
{
    llassert(!mPages || !mPages->outside(rec.rect));
    Rect nr;
    if (!mBuddy.alloc(want, nr))
    {
        return false;
    }
    const llprojectorgrid::Policy grid{llproxy::enabled()};
    if (grid.canMove(rec, nr.size))
    {
        const U32 saved_fbo = LLRenderTarget::sCurFBO;
        for (U32 unit = 0; unit < LL_NUM_TEXTURE_LAYERS; ++unit)
        {
            LLTexUnit* tex_unit = gGL.getTexUnit(unit);
            if (tex_unit && (tex_unit->getCurrTexture() == mAtlasL || (mTransAtlasL && tex_unit->getCurrTexture() == mTransAtlasL)))
            {
                tex_unit->unbind(tex_unit->getCurrType());
            }
        }
        if (grid.applies(rec))
        {
            const auto move = grid.transfer(rec,{rec.key,rec.rect,nr,false});
            // In this viewer avatars use a separate scratch target. S is
            // authoritative for both channels of the new fixed image.
            copyTile(mAtlasS,move.src,mAtlasL,move.dst);
            copyTile(mAtlasL,move.dst,mAtlasS,move.dst);
            if (mTransAtlasS && mTransAtlasL)
            {
                copyTile(mTransAtlasS,move.src,mTransAtlasL,move.dst);
                copyTile(mTransAtlasL,move.dst,mTransAtlasS,move.dst);
            }
        }
        else
        {
            const U32 guard = rec.grid.guard();
            blitTile(mFboS, rec.rect, mFboS, nr, guard);
            blitTile(rec.avatarInLayer ? mFboL : mFboS, rec.rect, mFboL, nr, guard);
            rec.lowres = true;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, saved_fbo);
        rec.layerRectValid = false; // the old footprint is in the old rect's texels
    }
    mBuddy.free(rec.rect);
    grid.place(rec, nr);
    ++mResizes;
    return true;
}

U32 LLProjectorShadows::desiredSize(const Record& rec) const
{
    return llshadowreceiver::width(rec.base, mLevel.level(), rec.receiver);
}

// The light set (spec 4.1): the position-based nearby lights plus every light that already has a record, in range of the
// camera's position (add at the reach, drop beyond reach + max(2 m, 10 %)). No view test, no screen area, no count cap
// (calcNearbyLights uses RenderLocalLightCount only as an on/off, >= 1; its six-light cap is the non-deferred path's).
void LLProjectorShadows::updateLightSet(LLCamera& camera)
{
    const LLVector3 cam_pos = camera.getOrigin();
    const F32 reach = spotReach(LLPipeline::RenderFarClip);
    const bool continuous = llshadowadmission::policy(gGLManager.mGLVersion).currentPose;

    for (auto& entry : mRecords)
    {
        entry.second.seen = false;
    }

    auto consider = [&](LLDrawable* drawable, bool allow_point) {
        const bool is_spot = eligible(drawable);
        const bool is_pt = !is_spot && allow_point && eligible_point(drawable);
        if (!is_spot && !is_pt)
        {
            return;
        }
        LLVOVolume* volume = drawable->getVOVolume();
        // A receiver inside the lighting sphere can still see this bulb.
        const F32 radius = volume->getLightRadius() * (continuous && is_pt ? 1.5f : 1.f);
        const F32 dist = camera_distance(drawable, cam_pos, radius);
        auto known = mKeyOf.find(drawable);
        const bool was_in = known != mKeyOf.end();
        const F32 eff_reach = reach;
        if (!inRange(was_in, dist, eff_reach))
        {
            return;
        }
        SpotGeom geom;
        if (!read_spot(drawable, geom))
        {
            return;
        }
        // the lamp's cells (one tile for a lamp up to about 93 degrees); a lamp edited to another grid starts again with the new cells
        const CellGrid grid = spot_grid(geom);
        U32 lamp = was_in ? known->second : 0u;
        if (was_in)
        {
            auto first = mRecords.find(lamp << 4);
            if (first == mRecords.end() || first->second.grid != grid)
            {
                dropLamp(lamp, drawable); // `known` is gone with it
                lamp = 0;
            }
        }
        if (lamp == 0)
        {
            // a record key is lamp << 4 | cell and the scheduler packs 28 bits: the lamp counter wraps inside 24 bits, skipping live ids
            constexpr U32 kLampIds = 1u << (kPoolKeyBits - 4);
            do
            {
                if (mNextKey >= kLampIds)
                {
                    mNextKey = 1;
                }
                lamp = mNextKey++;
            } while (mRecords.find(lamp << 4) != mRecords.end());
            mKeyOf[drawable] = lamp;
        }
        for (int cj = 0; cj < grid.gv; ++cj)
        {
            for (int ci = 0; ci < grid.gu; ++ci)
            {
                if (grid.cells() && !cube_face_needed(geom, ci))
                {
                    continue;
                }
                const U32 cell = grid.cells() ? (U32)ci : cellIndex(ci, cj);
                auto found = mRecords.find((lamp << 4) | cell);
                Record* rec = nullptr;
                if (found != mRecords.end())
                {
                    rec = &found->second;
                }
                else
                {
                    Record fresh;
                    fresh.key = (lamp << 4) | cell;
                    fresh.lamp = lamp;
                    fresh.cell = cell;
                    fresh.ci = ci;
                    fresh.cj = cj;
                    fresh.grid = grid;
                    fresh.drawable = drawable;
                    fresh.lastCpuMs = coldItemMs(mCostEmaMs); // a never-drawn record's prediction leaves room for several per frame
                    rec = &(mRecords[fresh.key] = fresh);
                }
                rec->seen = true;
                rec->camDist = dist;
            }
        }
    };

    // On GL 4.6 the entire eligible set gets records. Rank changes must
    // never reroute an illuminated bulb to the unshadowed lighting path.
    // Keep the previous selection only for the pre-4.6 viewer.
    constexpr size_t kMaxShadowPointLights = 16;
    std::vector<std::pair<F32, LLDrawable*>> point_candidates;
    for (const LLPipeline::Light& light : gPipeline.mNearbyLights)
    {
        if (continuous)
        {
            consider(light.drawable, true);
        }
        else if (eligible(light.drawable))
        {
            consider(light.drawable, false);
        }
        else if (eligible_point(light.drawable))
        {
            const F32 d = (light.drawable->getPositionAgent() - cam_pos).magVec();
            point_candidates.emplace_back(d, light.drawable);
        }
    }
    std::sort(point_candidates.begin(), point_candidates.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    size_t point_kept = 0;
    for (const auto& pc : point_candidates)
    {
        if (point_kept >= kMaxShadowPointLights)
        {
            break;
        }
        consider(pc.second, true);
        ++point_kept;
    }
    // lights that left mNearbyLights keep their record until their own drop distance (P14)
    std::set<LLDrawable*> held;
    for (auto& entry : mRecords)
    {
        if (!entry.second.seen)
        {
            held.insert(entry.second.drawable.get());
        }
    }
    for (LLDrawable* drawable : held)
    {
        consider(drawable, continuous || point_kept < kMaxShadowPointLights);
    }
    // everything not seen is out: free obsolete face tiles individually so editing a wide projector's
    // aspect/FOV drops only the unneeded side faces instead of wiping the entire lamp.
    std::vector<std::pair<U32, const LLDrawable*>> touched_lamps;
    for (auto it = mRecords.begin(); it != mRecords.end(); )
    {
        if (!it->second.seen)
        {
            touched_lamps.emplace_back(it->second.lamp, it->second.drawable.get());
            auto dead = it++;
            dropRecord(dead);
        }
        else
        {
            ++it;
        }
    }
    for (const auto& lamp : touched_lamps)
    {
        auto rem = mRecords.lower_bound(lamp.first << 4);
        if (rem == mRecords.end() || (rem->first >> 4) != lamp.first)
        {
            mKeyOf.erase(lamp.second);
        }
    }
}

void LLProjectorShadows::copyTile(U32 from_tex, const Rect& src, U32 to_tex, const Rect& dst)
{
    llassert(src.size == dst.size);
    llassert(!mPages || !mPages->direct(src) || (from_tex!=mAtlasS && from_tex!=mTransAtlasS));
    llassert(!mPages || !mPages->direct(dst) || (to_tex!=mAtlasS && to_tex!=mTransAtlasS));
    // GL 4.3 core, fetched by LLGLManager only at 4.3 and above (llgl.cpp). Test the version, not the
    // pointer: on Linux the function is linked directly and its address is never null (-Werror=address).
    if (gGLManager.mGLVersion >= 4.29f)
    {
        glCopyImageSubData(from_tex, GL_TEXTURE_2D, 0, (GLint)src.x, (GLint)src.y, 0, to_tex, GL_TEXTURE_2D, 0, (GLint)dst.x,
                           (GLint)dst.y, 0, (GLsizei)src.size, (GLsizei)src.size, 1);
    }
    else
    {
        // below GL 4.3: a blit between same-size rectangles with NEAREST gives the same bits
        blitTile((from_tex == mAtlasS || from_tex == mTransAtlasS) ? mFboS : mFboL, src,
                 (to_tex == mAtlasS || to_tex == mTransAtlasS) ? mFboS : mFboL, dst);
    }
}

// S -> L over a rectangle of a tile (C3). The same two paths as copyTile, so the texels are the same bits.
void LLProjectorShadows::copyTileTexels(const Rect& tile, const llprojectorpool::TexelRect& texels)
{
    llassert(!mPages || !mPages->direct(tile));
    if (texels.empty())
    {
        return;
    }
    const GLint x = (GLint)tile.x + texels.x0, y = (GLint)tile.y + texels.y0;
    const GLsizei w = texels.x1 - texels.x0, h = texels.y1 - texels.y0;
    if (gGLManager.mGLVersion >= 4.29f)
    {
        glCopyImageSubData(mAtlasS, GL_TEXTURE_2D, 0, x, y, 0, mAtlasL, GL_TEXTURE_2D, 0, x, y, 0, w, h, 1);
    }
    else
    {
        LLGLDisable scissor(GL_SCISSOR_TEST); // a blit is clipped by the scissor test
        glBindFramebuffer(GL_READ_FRAMEBUFFER, mFboS);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, mFboL);
        glBlitFramebuffer(x, y, x + w, y + h, x, y, x + w, y + h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    }
}

void LLProjectorShadows::copyAtlas(U32 from_tex, U32 to_tex)
{
    Rect all;
    all.size = mAtlasSize;
    copyTile(from_tex, all, to_tex, all);
}

// A tile into a tile of another size. For a cell (guard > 0) the whole tile goes first (the guard strips then hold the stretched edge,
// not stale data), then the interior over the interior: the lookup reads a cell at (guard + f * interior) / size, so the interiors are
// what must register across sizes.
void LLProjectorShadows::blitTile(U32 from_fbo, const Rect& src, U32 to_fbo, const Rect& dst, U32 guard)
{
    blitRect(from_fbo, src, to_fbo, dst);
    if (guard > 0 && src.size > 2 * guard && dst.size > 2 * guard)
    {
        Rect si = src, di = dst;
        si.x += guard;
        si.y += guard;
        si.size -= 2 * guard;
        di.x += guard;
        di.y += guard;
        di.size -= 2 * guard;
        blitRect(from_fbo, si, to_fbo, di);
    }
}

void LLProjectorShadows::blitRect(U32 from_fbo, const Rect& src, U32 to_fbo, const Rect& dst)
{
    LLGLDisable scissor(GL_SCISSOR_TEST); // a blit is clipped by the scissor test
    glBindFramebuffer(GL_READ_FRAMEBUFFER, from_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to_fbo);
    glBlitFramebuffer((GLint)src.x, (GLint)src.y, (GLint)(src.x + src.size), (GLint)(src.y + src.size), (GLint)dst.x, (GLint)dst.y,
                      (GLint)(dst.x + dst.size), (GLint)(dst.y + dst.size), GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    if (mTransAtlasS && mTransAtlasL)
    {
        // Transmittance atlas stores blocker depth in .a; GL_NEAREST prevents averaging depth with 1.0 across silhouettes.
        glBlitFramebuffer((GLint)src.x, (GLint)src.y, (GLint)(src.x + src.size), (GLint)(src.y + src.size), (GLint)dst.x, (GLint)dst.y,
                          (GLint)(dst.x + dst.size), (GLint)(dst.y + dst.size), GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
}

// Copy surviving fixed tiles S[old] -> L[new], then L -> S in full.
// Resized point faces are omitted from moves. Their destination bytes are
// undefined until the mandatory fixed draws complete.
void LLProjectorShadows::applyPlan(const std::vector<LayoutRequest>& requests, const RepackPlan& plan)
{
    const llprojectorgrid::Policy grid{llproxy::enabled()};
    const U32 saved_fbo = LLRenderTarget::sCurFBO;
    // L may still be a lighting unit's texture from the last frame
    for (U32 unit = 0; unit < LL_NUM_TEXTURE_LAYERS; ++unit)
    {
        LLTexUnit* tex_unit = gGL.getTexUnit(unit);
        if (tex_unit && (tex_unit->getCurrTexture() == mAtlasL || (mTransAtlasL && tex_unit->getCurrTexture() == mTransAtlasL)))
        {
            tex_unit->unbind(tex_unit->getCurrType());
        }
    }
    // L's tiles that hold avatars are S's again before the moves: the whole-atlas copy L -> S below must not carry an avatar into S
    // (the fixed layer). The avatar layers come back with the dynamic schedule of the frame (the tiles keep avatarInLayer).
    // (only when the whole-atlas copy runs: a repack with no moves leaves L's avatar layers as they are)
    if (!plan.moves.empty())
    {
        for (auto& entry : mRecords)
        {
            const Record& r = entry.second;
            if (r.placed && r.drawnFrame != 0 && r.avatarInLayer && !(mPages && mPages->outside(r.rect)))
            {
                copyTile(mAtlasS, r.rect, mAtlasL, r.rect);
                if (mTransAtlasS && mTransAtlasL)
                {
                    copyTile(mTransAtlasS, r.rect, mTransAtlasL, r.rect);
                }
            }
        }
    }
    for (const Move& allocation : plan.moves)
    {
        auto it = mRecords.find(allocation.key);
        if (it == mRecords.end())
        {
            continue;
        }
        const Move move = grid.transfer(it->second,allocation);
        if (move.copy)
        {
            copyTile(mAtlasS, move.src, mAtlasL, move.dst);
            if (mTransAtlasS && mTransAtlasL)
            {
                copyTile(mTransAtlasS, move.src, mTransAtlasL, move.dst);
            }
        }
        else
        {
            blitTile(mFboS, move.src, mFboL, move.dst, it->second.grid.guard());
            it->second.lowres = true; // drawn again at its new size
        }
    }
    if (!plan.moves.empty())
    {
        copyAtlas(mAtlasL, mAtlasS);
        if (mTransAtlasS && mTransAtlasL)
        {
            copyAtlas(mTransAtlasL, mTransAtlasS);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, saved_fbo);

    // L's tiles were rewritten (or moved): the avatar footprints of the old layout say nothing about the new one, the next layer pass of
    // each tile copies it whole (C3)
    if (!plan.moves.empty())
    {
        for (auto& entry : mRecords)
        {
            if (!mPages || !entry.second.placed || !mPages->outside(entry.second.rect))
                entry.second.layerRectValid = false;
        }
    }

    // adopt the layout: the allocator the plan ended with
    mBuddy = plan.buddy;
    for (size_t i = 0; i < requests.size(); ++i)
    {
        Record& rec = mRecords[requests[i].key];
        grid.place(rec, plan.placed[i]);
    }
    ++mRepacks;
}

// Only the display thread changes GL backing. A point cube enters the
// virtual atlas as a unit. Overflow stays in the dense allocator, with a
// lower detail level and the very same current-pose and filtering rules.
void LLProjectorShadows::placePages()
{
    auto& pages = *mPages;
    auto backing = [&](const Rect& r, bool on) { return pages.commit(r,on); };
    auto detach = [&](Record& r) {
        if (!r.placed) return;
        if (pages.outside(r.rect)) pages.give(r.rect);
        else mBuddy.free(r.rect);
        r.placed = false;
        llpointgrid::invalidate(r);
        r.avatarInLayer = false;
        r.layerFrame = 0;
        render_extract::avatar.history.erase(r.key);
    };
    for (auto& [key,r] : mRecords)
        if (!r.wantsPage && r.placed && pages.outside(r.rect)) detach(r);

    // Let bulbs claim complete groups first. The retained physical address
    // of a valid page is independent of every camera and avatar motion.
    for (bool point : {true,false})
    {
        for (auto it=mRecords.begin(); it!=mRecords.end(); ++it)
        {
            auto& first = it->second;
            if (point != llpointgrid::point(first.grid) || !first.wantsPage ||
                (point && first.cell != 0) || (first.placed && pages.outside(first.rect))) continue;
            const unsigned count = point ? 6 : 1;
            if (point)
            {
                auto end = it;
                unsigned faces = 0;
                while (end != mRecords.end() && end->second.lamp == first.lamp &&
                       end->second.cell == faces && end->second.wantsPage)
                {
                    ++faces;
                    ++end;
                }
                if (faces != count) continue;
            }
            llshadowpages::Group addresses;
            if (!pages.take(count, first.grid.guard(), addresses, backing)) continue;
            auto here = it;
            for (unsigned i=0; i<count; ++i,++here)
            {
                Record& r = here->second;
                detach(r);
                llpointgrid::place(r,addresses[i]);
            }
        }
    }
    pages.trim(backing);
}

// Places every record at the current level's sizes in a fresh layout (a level change, a tile that changed size, or a
// compaction when an arrival found no room). A layout that does not fit steps the level down once more.
bool LLProjectorShadows::relayout()
{
    const llprojectorgrid::Policy grid{llproxy::enabled()};
    std::vector<U32> bases;
    for (const auto& entry : mRecords)
    {
        if (!(mPages && entry.second.placed && mPages->outside(entry.second.rect)))
            bases.push_back(entry.second.base);
    }
    for (int attempt = 0; attempt <= kMaxLevel + 2; ++attempt)
    {
        std::vector<LayoutRequest> requests;
        requests.reserve(mRecords.size());
        for (const auto& entry : mRecords)
        {
            const Record& rec = entry.second;
            if (mPages && rec.placed && mPages->outside(rec.rect)) continue;
            LayoutRequest q;
            q.key = rec.key;
            q.size = desiredSize(rec);
            q.has_old = rec.placed;
            q.old_rect = rec.rect;
            q.drawn = grid.canMove(rec, q.size);
            requests.push_back(q);
        }
        const RepackPlan plan = planRepack(requests, mAtlasSize);
        if (plan.ok)
        {
            applyPlan(requests, plan);
            return true;
        }
        if (mReceiverFloor)
        {
            // Withdraw optional detail before any global level reduction.
            mReceiverFloor = 0;
            for (auto& entry : mRecords) entry.second.receiver.target = 0;
            continue;
        }
        if (!mLevel.update(bases, mAtlasSize, 0.f, true))
        {
            break; // already at the smallest tiles
        }
    }
    LL_WARNS_ONCE("ProjectorShadows") << "projector shadow tiles do not fit the atlas even at the smallest size; some projectors have no shadow" << LL_ENDL;
    return false;
}

// the level and the placement of this frame's light set (spec 4.2); true when a layout was applied
bool LLProjectorShadows::layoutChanged()
{
    if (mPages) placePages();
    const auto paged = [&](const Record& r) { return mPages && r.placed && mPages->outside(r.rect); };
    std::vector<U32> bases;
    bases.reserve(mRecords.size());
    for (const auto& entry : mRecords)
    {
        if (!paged(entry.second)) bases.push_back(entry.second.base);
    }
    bool need_relayout = mLevel.update(bases, mAtlasSize, gFrameIntervalSeconds.value(), false);
    mReceiverFloor = llshadowreceiver::assign(mRecords, mAtlasSize, mLevel.level(), paged);
    U32 resizes_now = 0;
    for (auto& entry : mRecords)
    {
        Record& rec = entry.second;
        if (paged(rec)) continue;
        const U32 want = desiredSize(rec);
        if (rec.placed && rec.rect.size != want)
        {
            // the tile's size changed (the camera position moved, or the lamp was edited): in place when the buddy has room for the new
            // rect; a level change (need_relayout) or no room repacks the whole layout, which places this tile at its size too
            if (!need_relayout)
            {
                // Lift every overlapping face together. Do not spread an
                // avatar crossing a cube seam across several displays.
                const bool protect = rec.receiver.active && rec.receiver.target != 0;
                if (!protect && resizes_now >= kMaxResizesPerFrame)
                {
                    ++mResizeDeferred; // a burst (many tiles crossing their band together) is spread over frames: this one keeps its size
                    continue;
                }
                if (resizeInPlace(rec, want))
                {
                    if (!protect) ++resizes_now;
                }
                else
                {
                    need_relayout = true;
                    ++mResizeRepacks;
                }
            }
        }
        else if (!rec.placed && !need_relayout)
        {
            Rect r;
            if (mBuddy.alloc(want, r))
            {
                llpointgrid::place(rec, r);
            }
            else
            {
                need_relayout = true; // no room: compact, and step the level down if that does not make room
            }
        }
    }
    if (!need_relayout)
    {
        return false;
    }
    // a level change or a resize moves tiles: the unplaced records are placed by the repack too
    return relayout();
}

// Fixed casters populate the final depth and tint in L. The two-layer
// path keeps S for later restoration under detailed moving geometry.
// The cull frustum comes from the light's matrices. The tile's size and
// view come from the light and the casters are held at full detail by the LOD pin (pinCasters, called from
// LLPipeline::renderShadow), so what the picture holds does not depend on the camera; only the tile's size follows the camera's
// position (a size change redraws it); the avatars are chosen by position alone.
void LLProjectorShadows::renderTile(Record& rec, Cause cause, bool dynamic)
{
    SpotGeom g;
    const llprojectorgrid::Policy grid{llproxy::enabled()};
    if (!read_spot(rec.drawable, g) ||
        (grid.applies(rec) && (g.isPoint || !rec.volumeValid || rec.volumeNc != grid.width(rec))) ||
        (llpointgrid::point(rec.grid) && (!g.isPoint || !rec.volumeValid || rec.volumeNc != rec.rect.size)))
    {
        return;
    }
    glm::mat4 view, proj;
    F32 far_clip = 0.f;
    if (rec.grid.cells())
    {
        cube_face_matrices(g, rec.ci, rec.rect.size, rec.grid.guard(), view, proj, far_clip);
    }
    else
    {
        spot_matrices(g, view, proj, far_clip);
    }

    const F64 cpu_start = LLTimer::getTotalSeconds();

    // One policy per pool lifetime. In direct slabs the S coordinates
    // are intentionally uncommitted. L was unbound before this group.
    const bool direct = mPages && mPages->direct(rec.rect);
    llassert(!direct || grid.proxy);
    const U32 target = direct ? mFboL : mFboS;
    const bool tint = (direct ? mTransAtlasL : mTransAtlasS) != 0;
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    LLRenderTarget::sCurFBO = target;
    const S32 n = (S32)rec.rect.size;
    gGLViewport[0] = (S32)rec.rect.x;
    gGLViewport[1] = (S32)rec.rect.y;
    gGLViewport[2] = n;
    gGLViewport[3] = n;
    glViewport(gGLViewport[0], gGLViewport[1], n, n);
    LLRenderTarget::sCurResX = (U32)n;
    LLRenderTarget::sCurResY = (U32)n;
    // The local scope has already set a positive alpha cutoff on every
    // variant. Only the dither branch reads the origin. Keep the explicit
    // per-tile update if that policy ever returns to dither.
    if constexpr (LLLocalShadowGL::kLocalAlphaCutoff <= 0.f)
        LLLocalShadowGL::setTileOrigin((F32)rec.rect.x, (F32)rec.rect.y);

    // the LOD pin's books for this render: what the tile meets from here on is what it holds afterwards
    mPins.beginRender(rec.key);
    mRenderingRec = &rec;
    mRenderVolume = rec.volume;
    LLPipeline::sLocalShadowPass = LLPipeline::LOCAL_SHADOW_STATIC;

    {
        LLGLEnable scissor(GL_SCISSOR_TEST);
        glScissor(gGLViewport[0], gGLViewport[1], n, n);
        {
            LLGLDepthTest depth(GL_TRUE, GL_TRUE, GL_LESS);
            if (tint)
            {
                gGL.setColorMask(true, true);
                glClearColor(1.f, 1.f, 1.f, 1.f);
                glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);
                gGL.setColorMask(false, false);
            }
            else
            {
                glClear(GL_DEPTH_BUFFER_BIT); // only the tile: the scissor
            }
        }

        set_current_modelview(view);
        set_current_projection(proj);
        set_last_modelview(view);
        set_last_projection(proj);

        LLCamera shadow_cam = *LLViewerCamera::getInstance();
        shadow_cam.setFar(far_clip);
        shadow_cam.setOrigin(g.origin);
        LLViewerCamera::updateFrustumPlanes(shadow_cam, false, false, true);

        static LLCullResult result;
        LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_SPOT_SHADOW0;
        LLPipeline::RenderSpotLight = rec.drawable;
        // Match Legacy (pipeline.cpp): depth_clamp=false so concentric lamp shades between the projector's
        // virtual apex and near_clip are clipped instead of clamped to z=0 and sealing shut the fixture's light.
        gPipeline.renderShadow(view, proj, shadow_cam, result, /*depth_clamp=*/false, /*has_trans=*/tint);
        LLPipeline::RenderSpotLight = nullptr;
        gGL.flush(); // what the immediate-mode batch holds goes to the tile before the framebuffer changes
    }
    LLPipeline::sLocalShadowPass = LLPipeline::LOCAL_SHADOW_NONE;
    mRenderingRec = nullptr;
    // the objects the tile held and did not meet again (they left the light, or are gone) go back to the camera's LOD
    for (const Id128& id : mPins.endRender(rec.key))
    {
        unpinObject(id);
    }
    // renderShadow must leave the framebuffer it was given (debug check of spec 4.8)
    llassert(LLRenderTarget::sCurFBO == target);

    if (!direct)
    {
        copyTile(mAtlasS, rec.rect, mAtlasL, rec.rect);
        if (mTransAtlasS && mTransAtlasL)
            copyTile(mTransAtlasS, rec.rect, mTransAtlasL, rec.rect);
    }
    F32 avatar_ms = 0.f;
    bool avatar_drawn = false;
    // The replacement schedule publishes dynamic geometry only after all
    // fixed draws finish. A rebuild (including a first fill) starts with S.
    const bool compose = !llshadowadmission::policy(gGLManager.mGLVersion).currentPose;
    if (compose && rec.holdsAvatar)
    {
        const F64 face_start = LLTimer::getTotalSeconds();
        const FaceAvatars face = faceAvatars(rec, view, proj, g.origin);
        avatar_ms = (F32)((LLTimer::getTotalSeconds() - face_start) * 1000.0);
        if (!face.rect.empty()) // an empty footprint draws nothing
        {
            avatar_ms += drawAvatars(rec, face, view, proj, g.origin, far_clip);
            avatar_drawn = true;
        }
        rec.layerRect = face.rect;
    }
    else
    {
        rec.layerRect = llprojectorpool::TexelRect();
    }
    rec.layerRectValid = true;
    mLastFrameAvatarDraws += compose && rec.holdsAvatar ? rec.avatarCount : 0;

    // the pose this tile now holds: the lookup matrix is built from it
    LLProjectorShadows::Record& r = rec;
    r.drawn.originGlobal = gAgent.getPosGlobalFromAgent(g.origin);
    r.drawn.rot = g.rot;
    r.drawn.scale = g.scale;
    r.drawn.fov = g.fov;
    r.drawn.radius = g.radius;
    r.drawn.dist = g.dist;
    r.drawn.width = rec.rect.size;
    r.drawn.isPoint = g.isPoint;
    r.drawn.valid = true;
    r.drawnPose = r.curPose;
    r.drawnFrame = LLFrameTimer::getFrameCount();
    if (r.pending && cause != Cause::Lamp && cause != Cause::Avatar && cause != Cause::Lowres && cause != Cause::New)
    {
        // a change that reached the pool at the start of this frame (or the end of the last) is on screen after this render
        const F32 waited_ms = (F32)((LLTimer::getTotalSeconds() - r.dirtyTime) * 1000.0) + gFrameIntervalSeconds.value() * 1000.f;
        mDirtyAgeMsMax = llmax(mDirtyAgeMsMax, waited_ms);
        ++mDirtyRenders;
    }
    r.pending = false;
    r.dirtyFrame = 0;
    r.dirtyTime = 0.0;
    r.lowres = false;
    r.avatarInLayer = compose && r.holdsAvatar;
    r.layerFrame = compose ? r.drawnFrame : 0;
    const F32 ms = (F32)((LLTimer::getTotalSeconds() - cpu_start) * 1000.0);
    r.lastCpuMs = llmax(ms - avatar_ms, 0.f); // the fixed layer's cost; the avatar layer's is lastAvatarMs
    if (avatar_drawn)
    {
        r.lastAvatarMs = llprojectorpool::smoothedCostMs(r.lastAvatarMs, avatar_ms);
    }
    mCostEmaMs += 0.2f * (r.lastCpuMs - mCostEmaMs);
    mLastFrameRenderMs += ms;
    frameLedger().add(ms);
    ++mLastFrameRenders;
    ++mTileRenders;
    mCauses.add(cause);
    if (dynamic)
    {
        ++mDynamicRenders;
        ++mLastFrameDynamic;
    }
    else
    {
        ++mStaticRenders;
        ++mLastFrameStatic;
    }
}

// The dynamic layer of one tile (P4): the avatars in the light, drawn into L over the tile's copy of S. The tile's cull comes from
// the light's pose the tile holds (view, proj, origin), the avatar partitions and the worn objects are the only things it draws
// (LLPipeline::LOCAL_SHADOW_DYNAMIC), and no camera test enters: an avatar behind the camera, or an impostor, casts like any other.
// Depth is not cleared (S's copy is in L); the depth test composes the two layers. Leaves L's framebuffer bound.
namespace
{
    struct AvatarCaster
    {
        LLVOAvatar* avatar;
        Aabb box;
        bool own = false; // the user's own avatar (gAgentAvatarp): its faces are drawn every frame
    };

    // Classification, selected draws and private reference draws use one
    // immutable caster list. No avatar pointers are kept across updates.
    struct CasterScope
    {
        using List=std::vector<AvatarCaster>;
        inline static thread_local const List* current=nullptr;
        const List* previous=current;
        explicit CasterScope(const List* snapshot) { current=snapshot; }
        ~CasterScope() { current=previous; }
    };

    // The avatars that cast into a light (as the avatar pool's renderShadow draws them): not dead, not a UI avatar, not too slow,
    // a normal appearance (no jelly doll, RLV silhouette, derendered or too complex avatar), and with RenderAvatarFriendsOnly only
    // a friend, the agent or a control avatar. Nothing here reads the camera.
    std::vector<AvatarCaster> casting_avatars()
    {
        static LLCachedControl<bool> friends_only(gSavedSettings, "RenderAvatarFriendsOnly", false);
        std::vector<AvatarCaster> out;
        for (LLCharacter* character : LLCharacter::sInstances)
        {
            LLVOAvatar* avatar = static_cast<LLVOAvatar*>(character);
            if (!avatar || avatar->isDead() || avatar->mDrawable.isNull() || avatar->isUIAvatar() || avatar->isTooSlow() ||
                !avatarPresented(*avatar) ||
                avatar->getOverallAppearance() != LLVOAvatar::AOA_NORMAL ||
                (friends_only() && !avatar->isControlAvatar() && !avatar->isSelf() && !avatar->isBuddy()))
            {
                continue;
            }
            const LLVector4a* ext = avatar->mDrawable->getSpatialExtents();
            if (!ext)
            {
                continue;
            }
            AvatarCaster c;
            c.avatar = avatar;
            c.own = avatar->isSelf();
            for (int i = 0; i < 3; ++i)
            {
                // Pad spatial extents slightly so moving avatars and rigged attachments near cell/frustum edges never pop
                c.box.lo[i] = ext[0].getF32ptr()[i] - 0.5f;
                c.box.hi[i] = ext[1].getF32ptr()[i] + 0.5f;
            }
            out.push_back(c);
        }
        return out;
    }
}

bool llcomposite::beginLights(bool mainView)
{
    Pass& p=pass;
    p.available=false;
    if (!mainView || !p.program || p.program!=gDeferredLightProgram.mProgramObject ||
        p.frame!=LLFrameTimer::getFrameCount() || p.people.empty()) return false;
    LL_PROFILE_ZONE_SCOPED;
    if (++p.meter.frames==65) { --p.meter.frames; p.meter.report(); ++p.meter.frames; }
    p.meter.frameMs+=gFrameIntervalSeconds.value()*1000.;
    if (!llcompositeowner::texture()) { ++p.meter.ownerMiss; return false; }
    if (!p.support()) { ++p.meter.supportMiss; return false; }
    ++p.meter.planes;
    if (!p.gpu.raster && !p.gpu.init()) { p.gpu.release(); p.program=0; return false; }
    for (auto& c:p.people) c.needed=false;
    p.meter.candidates+=U32(p.people.size());
    return true;
}

void LLProjectorShadows::requestComposite(const LLDrawable* light) const
{
    auto& p=llcomposite::pass;
    ++p.meter.pointDraws;
    // Verify the six consecutive ready records and common drawn pose, as
    // hasPointShadow does on the current-pose path used by setupLight.
    const auto key=mKeyOf.find(light);
    if (!active() || !mPages || !mTransAtlasL || !mTransAtlasS || key==mKeyOf.end())
    {
        ++p.meter.noCube;
        return;
    }
    auto it=mRecords.lower_bound(key->second<<4);
    if (!llpointgrid::completeCube(it,mRecords.end(),key->second))
    {
        ++p.meter.noCube;
        return;
    }
    std::array<const Record*,6> faces{};
    const Record* ref=nullptr;
    for (auto& face:faces)
    {
        face=&it->second;
        if (!ref || face->drawnFrame>ref->drawnFrame) ref=face;
        ++it;
    }
    const auto origin=gAgent.getPosAgentFromGlobal(ref->drawn.originGlobal);
    p.request(faces,*ref,origin[2]-p.ground,ref->drawn.dist+ref->drawn.radius*1.5f);
}

void llcomposite::prepareLights()
{
    Pass& p=pass;
    if (std::none_of(p.people.begin(),p.people.end(),[](const auto& c){ return c.needed; })) return;
    LL_PROFILE_ZONE_SCOPED;
    const auto now=casting_avatars();
    if (now.size()!=p.people.size()) { ++p.meter.censusMiss; return; }
    const F64 then=LLTimer::getTotalSeconds();
    p.assets.beginFrame();
    p.xyz.clear(); p.uv.clear(); p.vertices.clear(); p.indices.clear(); p.parts.clear();
    // The local wearer gets first access to the bounded topology worker.
    for (bool own:{true,false})
        for (size_t i=0;i<now.size();++i)
        {
            if (now[i].own!=own) continue;
            auto& c=p.people[i];
            if (now[i].avatar->getID()!=c.id) { ++p.meter.censusMiss; return; }
            c.first=c.count=0;
            c.complete=false;
            if (!c.needed) continue;
            c.wearer=own;
            const auto prior=p.assets.deferred;
            p.pose(c,*now[i].avatar);
            if (own)
            {
                if (c.complete) ++p.meter.ownPosed;
                else ++p.meter.ownIncomplete;
                p.meter.ownDeferred+=p.assets.deferred-prior;
            }
            if (c.complete) ++p.meter.posed;
            else ++p.meter.incomplete;
        }
    p.meter.deferred+=p.assets.deferred;
    if (!p.indices.empty())
    {
        for (auto& c:p.people) if (c.needed && !c.complete) p.guard(c);
        p.pack();
        p.available=glGetError()==GL_NO_ERROR;
        if (!p.available) ++p.meter.uploadMiss;
    }
    p.meter.poseMs+=(LLTimer::getTotalSeconds()-then)*1000.;
}

// All intersecting casters on an exhaustive draw. The bounded paths retain
// their A_max limit. Every occupied face covers its whole guarded tile.
LLProjectorShadows::FaceAvatars LLProjectorShadows::faceAvatars(const Record& rec, const glm::mat4& view, const glm::mat4& proj, const LLVector3& origin) const
{
    FaceAvatars face;
    std::vector<std::pair<F32, const AvatarCaster*>> in_light;
    const auto fallback=CasterScope::current ? CasterScope::List{} : casting_avatars();
    const auto& casters=CasterScope::current ? *CasterScope::current : fallback;
    const auto policy = llshadowadmission::policy(gGLManager.mGLVersion);
    // The exhaustive list is only used for membership. Rendering follows
    // the original draw pools, irrespective of the order in this vector.
    if (policy.currentPose)
    {
        face.avatars.reserve(rec.avatarCount);
        for (const auto& c:casters)
            if (intersects(rec.volume,c.box)) face.avatars.push_back(c.avatar);
        if (!face.avatars.empty()) face.rect=llprojectorpool::wholeTileRect(rec.rect.size);
        return face;
    }
    for (const AvatarCaster& c : casters)
    {
        if (intersects(rec.volume, c.box))
        {
            const LLVector3 centre((c.box.lo[0] + c.box.hi[0]) * 0.5f, (c.box.lo[1] + c.box.hi[1]) * 0.5f, (c.box.lo[2] + c.box.hi[2]) * 0.5f);
            in_light.emplace_back((centre - origin).magVecSquared(), &c);
        }
    }
    std::sort(in_light.begin(), in_light.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    const size_t count=policy.casterCount(in_light.size(),kAvatarDrawsMax);
    for (size_t i = 0; i < count; ++i)
    {
        const AvatarCaster& c = *in_light[i].second;
        face.avatars.push_back(c.avatar);
    }
    const U32 n = rec.rect.size;
    // Always cover the whole tile: clipping avatars to mDrawable->getSpatialExtents() slices moving
    // avatars and rigged attachments (skirts, hair) in half whenever SL's spatial extents lag.
    if (!face.avatars.empty())
    {
        face.rect = llprojectorpool::wholeTileRect(n);
    }
    return face;
}

F32 LLProjectorShadows::drawAvatars(Record& rec, const FaceAvatars& face, const glm::mat4& view, const glm::mat4& proj, const LLVector3& origin, F32 far_clip)
{
    if (llproxy::enabled()) return 0.f;
    const F64 cpu_start = LLTimer::getTotalSeconds();

    auto& probe = render_extract::avatar;
    const GLuint target = probe.replay ? probe.gpu.shadow : mFboL;
    if (probe.enabled && !probe.replay)
        probe.history[rec.key] = {probe.frame, U32(face.avatars.size()),
                                  std::find(face.avatars.begin(), face.avatars.end(), gAgentAvatarp.get()) != face.avatars.end(),
                                  probe.whole ? LLVector3::zero : probe.joints[1]};
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    LLRenderTarget::sCurFBO = target;
    const S32 n = (S32)rec.rect.size;
    gGLViewport[0] = (S32)rec.rect.x;
    gGLViewport[1] = (S32)rec.rect.y;
    gGLViewport[2] = n;
    gGLViewport[3] = n;
    glViewport(gGLViewport[0], gGLViewport[1], n, n);
    LLRenderTarget::sCurResX = (U32)n;
    LLRenderTarget::sCurResY = (U32)n;
    if constexpr (LLLocalShadowGL::kLocalAlphaCutoff <= 0.f)
        LLLocalShadowGL::setTileOrigin((F32)rec.rect.x, (F32)rec.rect.y);
    LLPipeline::sLocalShadowPass = LLPipeline::LOCAL_SHADOW_DYNAMIC;

    const auto& face_avatars = face.avatars;
    LLPipeline::sLocalShadowAvatars = &face_avatars;
    if (llshadowadmission::policy(gGLManager.mGLVersion).currentPose)
        render_extract::casterVisits(rec.lamp,llpointgrid::point(rec.grid),face_avatars.data(),U32(face_avatars.size()));

    {
        // the draw is limited to the footprint (C3): outside it L stays S's copy, which is what makes the next pass's copy exact
        LLGLEnable scissor(GL_SCISSOR_TEST);
        glScissor(gGLViewport[0] + face.rect.x0, gGLViewport[1] + face.rect.y0, llmax(face.rect.x1 - face.rect.x0, 0), llmax(face.rect.y1 - face.rect.y0, 0));

        set_current_modelview(view);
        set_current_projection(proj);
        set_last_modelview(view);
        set_last_projection(proj);

        LLCamera shadow_cam = *LLViewerCamera::getInstance();
        shadow_cam.setFar(far_clip);
        shadow_cam.setOrigin(origin);
        LLViewerCamera::updateFrustumPlanes(shadow_cam, false, false, true);

        static LLCullResult result;
        LLViewerCamera::sCurCameraID = LLViewerCamera::CAMERA_SPOT_SHADOW0;
        LLPipeline::RenderSpotLight = rec.drawable;
        llshadowreuse::Draw reuse(glm::value_ptr(view),glm::value_ptr(proj),probe.replay);
        // Restrict only the detailed, current-pose overlay. Keep the dense
        // reference for captures and for unknown or transitioning layouts.
        if (mPages && llcomposite::pass.program && !probe.enabled && !probe.replay &&
            llshadowreuse::Draw::current && rec.drawn.valid && !rec.lowres && !rec.pending &&
            rec.rect.size==rec.drawn.width && llprojectorpool::cellInterior(rec.rect.size,rec.grid.guard())==512 &&
            !llprojectorpool::poseChanged(rec.drawnPose,rec.curPose))
        {
            const auto& d=rec.drawn;
            SpotGeom light;
            if (read_spot(rec.drawable,light) && light.isPoint==d.isPoint && light.radius==d.radius &&
                (light.origin-origin).magVecSquared()<=.000009f &&
                (d.isPoint || (light.rot==d.rot && light.scale==d.scale && light.fov==d.fov && d.dist>=.01f)))
            {
                const auto vec=[](const LLVector3& v) { return llshadowranges::Vec{v[0],v[1],v[2]}; };
                const float ty=d.isPoint ? 1.f : tanf(.5f*d.fov);
                const float tx=d.isPoint ? 1.f : ty*d.scale[VX]/d.scale[VY];
                const float radius=1.5f*d.radius;
                reuse.face.meter=&mPages->demand;
                reuse.face.configure(vec(rec.drawable->getPositionAgent()),vec(origin),radius,far_clip,
                                     rec.grid.cells() ? 1.f : std::max(tx,ty));
                // setupSpotLight's authored frustum must have positive
                // near and a non-inverted far plane for a one-sided beam.
                if (!d.isPoint && rec.grid.cells() && radius>d.scale[VZ]+.01f)
                    reuse.face.beam(vec(LLVector3(0,0,-1)*d.rot),vec(LLVector3(1,0,0)*d.rot),
                                    vec(LLVector3(0,1,0)*d.rot),tx,ty);
            }
        }
        gPipeline.renderShadow(view, proj, shadow_cam, result, /*depth_clamp=*/false, /*has_trans=*/false);
        LLPipeline::RenderSpotLight = nullptr;
        gGL.flush(); // what the immediate-mode batch holds goes to the tile before the framebuffer changes
    }
    LLPipeline::sLocalShadowPass = LLPipeline::LOCAL_SHADOW_NONE;
    LLPipeline::sLocalShadowAvatars = nullptr;
    llassert(LLRenderTarget::sCurFBO == target);
    return (F32)((LLTimer::getTotalSeconds() - cpu_start) * 1000.0);
}

// The avatar layer alone: the tile's fixed layer is unchanged, so L's tile is S's tile again (the avatars of the last draw, which
// may have moved or left, are gone) and the avatars in the light now are drawn over it. From the pose the tile holds, the one its
// lookup matrix is built from.
void LLProjectorShadows::renderLayer(Record& rec)
{
    if (llproxy::enabled()) return;
    if (!llpointgrid::ready(rec))
    {
        return;
    }
    const F64 cpu_start = LLTimer::getTotalSeconds();
    SpotGeom g;
    g.origin = gAgent.getPosAgentFromGlobal(rec.drawn.originGlobal);
    g.rot = rec.drawn.rot;
    g.scale = rec.drawn.scale;
    g.fov = rec.drawn.fov;
    g.radius = rec.drawn.radius;
    g.dist = rec.drawn.dist;
    g.isPoint = rec.drawn.isPoint;
    glm::mat4 view, proj;
    F32 far_clip = 0.f;
    if (rec.grid.cells())
    {
        cube_face_matrices(g, rec.ci, rec.rect.size, rec.grid.guard(), view, proj, far_clip);
    }
    else
    {
        spot_matrices(g, view, proj, far_clip);
    }

    // C3: restore what the last pass drew over (its rectangle) and what this one will draw over (the new rectangle), not the whole tile;
    // an unknown old rectangle (a fresh or repacked atlas) is the whole tile
    F32 avatar_ms = 0.f;
    FaceAvatars face;
    if (rec.holdsAvatar)
    {
        const F64 face_start = LLTimer::getTotalSeconds();
        face = faceAvatars(rec, view, proj, g.origin);
        avatar_ms = (F32)((LLTimer::getTotalSeconds() - face_start) * 1000.0);
    }
    // renderTile already copied the complete fixed layer during this
    // update. Reuse that copy only while L still has no avatar writes.
    if (!(rec.drawnFrame == LLFrameTimer::getFrameCount() && rec.layerRectValid &&
          rec.layerRect.empty() && !rec.avatarInLayer))
        copyTileTexels(rec.rect, llprojectorpool::layerCopyRect(rec.layerRectValid, rec.layerRect, face.rect, rec.rect.size));
    if (rec.holdsAvatar && !face.rect.empty()) // an empty footprint draws nothing, and says nothing about the cost of a draw
    {
        avatar_ms += drawAvatars(rec, face, view, proj, g.origin, far_clip);
        rec.lastAvatarMs = llprojectorpool::smoothedCostMs(rec.lastAvatarMs, avatar_ms);
    }
    rec.layerRect = face.rect; // empty when no avatar is in the light: L is S again
    rec.layerRectValid = true;
    rec.avatarInLayer = rec.holdsAvatar;
    rec.layerFrame = LLFrameTimer::getFrameCount();
    const F32 ms = (F32)((LLTimer::getTotalSeconds() - cpu_start) * 1000.0);
    mLastFrameRenderMs += ms;
    frameLedger().add(ms);
    ++mLastFrameRenders;
    ++mTileRenders;
    ++mLayerRenders;
    ++mLastFrameLayer;
    mLastFrameAvatarDraws += rec.holdsAvatar ? rec.avatarCount : 0;
    mCauses.add(Cause::Avatar);
}

namespace
{
    // The light's view volume for the change tests, from the pose the tile is drawn with: the pyramid of its render frustum
    // (spot_matrices: perspective(fov, scale.x / scale.y)), in agent space. It is the same region the tile's cull sees, so the
    // objects the LOD pin holds (the cull's, inside this volume) are the objects a change dirties the tile for. Camera
    // independent by construction: only the lamp's pose enters.
    Pyramid light_volume(const SpotGeom& g, F32 far_clip)
    {
        LLVector3 fwd(0.f, 0.f, -1.f), right(1.f, 0.f, 0.f), up(0.f, 1.f, 0.f);
        fwd *= g.rot;
        right *= g.rot;
        up *= g.rot;
        const F32 aspect = g.scale.mV[VY] > 0.f ? g.scale.mV[VX] / g.scale.mV[VY] : 1.f;
        const F32 tan_y = tanf(g.fov * 0.5f);
        return makePyramid(g.origin.mV, fwd.mV, right.mV, up.mV, tan_y * aspect, tan_y, llmax(g.dist, 0.001f), far_clip);
    }

    // The volume of one tile for the change tests: a lamp of one tile has the lamp's (light_volume); a cell has its sub-pyramid. With the
    // guard (guard = true, at the tile's size nc) it is the region the tile's render sees: an object that only a neighbour's guard holds
    // changes this tile too. Without it, the cell's own interior: the camera position's distance (the sizing) and the avatar's cadence.
    Pyramid cell_volume(const SpotGeom& g, F32 far_clip, const CellGrid& grid, int ci, int cj, U32 nc, bool guard)
    {
        if (!grid.cells())
        {
            return light_volume(g, far_clip);
        }
        LLVector3 right, up, look;
        cube_face_basis(ci, right, up, look);
        right *= g.rot;
        up *= g.rot;
        look *= g.rot;
        const F32 near_clip = cube_near_clip(g);
        const U32 ni = cellInterior(nc, grid.guard());
        const F32 t_guard = (guard && nc > 2 * grid.guard()) ? (F32)nc / (F32)llmax(ni, 1u) : 1.0f;
        return makePyramid(g.origin.mV, look.mV, right.mV, up.mV, t_guard, t_guard, near_clip, far_clip);
    }

    Pose light_pose(const SpotGeom& g, LLDrawable* drawable)
    {
        Pose p;
        LLVOVolume* volume = drawable ? drawable->getVOVolume() : nullptr;
        LLViewerRegion* region = volume ? volume->getRegion() : nullptr;
        // region-local and the region's handle, never agent space: a region crossing shifts agent space without moving the lamp
        LLVector3d local = gAgent.getPosGlobalFromAgent(g.origin);
        if (region)
        {
            p.region = region->getHandle();
            local -= region->getOriginGlobal();
        }
        for (int i = 0; i < 3; ++i)
        {
            p.pos[i] = (F32)local.mdV[i];
            p.scale[i] = g.scale.mV[i];
        }
        for (int i = 0; i < 4; ++i)
        {
            p.rot[i] = g.rot.mQ[i];
        }
        p.fov = g.fov;
        p.radius = g.radius;
        return p;
    }

    Id128 id_of(const LLUUID& uuid)
    {
        Id128 id;
        static_assert(sizeof(id) == UUID_BYTES, "an object id is 16 bytes");
        memcpy(&id, uuid.mData, sizeof(id));
        return id;
    }

    // one tile lets go of an object (a prim or a tree)
    void lower_pin(LLViewerObject* object)
    {
        if (LLVOVolume* volume = object ? dynamic_cast<LLVOVolume*>(object) : nullptr)
        {
            volume->unpinLampLOD();
        }
        else if (LLVOTree* tree = object ? dynamic_cast<LLVOTree*>(object) : nullptr)
        {
            tree->unpinLampLOD();
        }
    }

    // A volume casts nothing into a tile when every face is fully transparent (and none has a glTF material, whose alpha is its
    // own): holding it at full detail would only cost triangles.
    bool volume_casts(const LLVOVolume* volume)
    {
        const S32 faces = volume->getNumTEs();
        for (S32 i = 0; i < faces; ++i)
        {
            const LLTextureEntry* te = volume->getTE((U8)i);
            if (!te || te->getColor().mV[VALPHA] > 0.004f || te->getGLTFRenderMaterial())
            {
                return true;
            }
        }
        return faces == 0;
    }
}

void LLProjectorShadows::unpinObject(const Id128& id)
{
    LLUUID uuid;
    memcpy(uuid.mData, &id, sizeof(id));
    lower_pin(gObjectList.findObject(uuid));
}

// The object of a drawable that is going away is no longer held by any tile: an object created later with the same id is a new
// object (its counter is zero) and must be pinned by its first render, not skipped as "already held". If the object lives on (its
// drawable was rebuilt), the counters this pool raised on it are lowered.
void LLProjectorShadows::forgetPinned(const LLDrawable* drawable)
{
    const LLViewerObject* object = drawable->getVObj();
    if (!object || LLApp::isExiting())
    {
        return;
    }
    const uint32_t n = mPins.forget(id_of(object->getID()));
    if (n == 0)
    {
        return;
    }
    LLViewerObject* live = gObjectList.findObject(object->getID());
    for (uint32_t i = 0; live && i < n; ++i)
    {
        lower_pin(live);
    }
}

void LLProjectorShadows::unpinTile(U32 key)
{
    const std::vector<Id128> held = mPins.releaseTile(key);
    if (LLApp::isExiting())
    {
        return; // the objects are going with the world: nothing to give back
    }
    for (const Id128& id : held)
    {
        unpinObject(id);
    }
}

void LLProjectorShadows::pinDrawable(LLDrawable* drawable)
{
    LLViewerObject* object = drawable && !drawable->isDead() ? drawable->getVObj().get() : nullptr;
    if (!object || object->isDead())
    {
        return;
    }
    LLVOVolume* volume = drawable->getVOVolume();
    LLVOTree* tree = volume ? nullptr : dynamic_cast<LLVOTree*>(object);
    if (!volume && !tree)
    {
        return;
    }
    if (volume && (volume->isRiggedMesh() || volume->getAvatar() || volume->isAttachment() || volume->isHUDAttachment() || !volume_casts(volume)))
    {
        return;
    }
    Aabb box;
    if (!LLShadowDirtyFeed::extentsOf(drawable, box) || !intersects(mRenderVolume, box))
    {
        return; // not in this light's volume: the object's detail is the camera's business
    }
    if (mPins.touch(mRenderingRec->key, id_of(object->getID())))
    {
        // raises it to the full detail and rebuilds once; the tile is drawn again with it, then holds
        if (volume)
        {
            volume->pinLampLOD();
        }
        else
        {
            tree->pinLampLOD();
        }
    }
}

// The LOD pin (spec 4.4, D6): every volume the tile is about to draw, inside the light's volume, is held at full detail. Without
// it, the caster's LOD follows the camera's distance (calcLOD) and the tile would have to be drawn again as the camera moves.
void LLProjectorShadows::pinCasters(LLCullResult& result)
{
    if (!mRenderingRec || !on_main_thread())
    {
        return;
    }
    auto pin_group = [this](LLSpatialGroup* group) {
        if (!group || group->isDead())
        {
            return;
        }
        for (LLSpatialGroup::element_iter i = group->getDataBegin(); i != group->getDataEnd(); ++i)
        {
            if ((*i)->hasDrawable())
            {
                pinDrawable((LLDrawable*)(*i)->getDrawable());
            }
        }
    };
    for (LLCullResult::sg_iterator i = result.beginVisibleGroups(); i != result.endVisibleGroups(); ++i)
    {
        pin_group(*i);
    }
    for (LLCullResult::sg_iterator i = result.beginDrawableGroups(); i != result.endDrawableGroups(); ++i)
    {
        pin_group(*i);
    }
}

void LLProjectorShadows::update(LLCamera& camera)
{
    if (!on_main_thread() || LLApp::isExiting() || gCubeSnapshot)
    {
        return;
    }
    if (!wanted())
    {
        return;
    }
    const U32 frame = LLFrameTimer::getFrameCount();
    if (mFrame == frame)
    {
        return; // once a frame
    }
    mFrame = frame;
    if (!active())
    {
        if (LLTimer::getTotalSeconds() < mNextAllocTry || !ensureAllocated())
        {
            return;
        }
    }
    mLastFrameRenderMs = 0.f;
    mLastFrameRenders = 0;
    mLastFrameStatic = 0;
    mLastFrameDynamic = 0;
    mLastFrameLayer = 0;
    mLastFrameAvatarDraws = 0;
    frameLedger().begin(frame);
    auto& probe = render_extract::avatar;
    const auto policy = llshadowadmission::policy(gGLManager.mGLVersion);
    const bool scheduled = policy.currentPose;
    const llprojectorgrid::Policy grid{llproxy::enabled()};
    unsigned display=0;
    if (scheduled && probe.whole && !render_extract::wholeTrace(display)) probe.release();
    probe.start(frame);
    if (grid.proxy && probe.enabled)
    {
        // Detailed redraws are intentionally suppressed for proxy lamps.
        // Keep whole-avatar geometry capture, but never report a comparison
        // between two copies of the same fixed map as an independent replay.
        probe.enabled = false;
        LL_WARNS_ONCE("ProjectorShadows") << "Detailed avatar replay unavailable for proxy lamps" << LL_ENDL;
    }

    // the scene's changes since the last frame (swapped before any render of this frame, so a change a render itself causes
    // lands in the next frame: F9)
    const std::vector<DirtyBox>& boxes = LLShadowDirtyFeed::beginFrame(frame);
    const bool everything = LLShadowDirtyFeed::everything();
    const auto& motion=llshadowmotion::applied();
    if (mPages)
    {
        mPages->motion.examined+=motion.examined;
        mPages->motion.paired+=motion.paired;
        mPages->motion.inspected+=motion.inspected;
        mPages->motion.unchanged+=motion.unchanged;
        mPages->motion.stable+=motion.stable;
    }
    mDirtyBoxes = (U32)boxes.size();

    updateLightSet(camera);

    // One population snapshot for both receiver sizing and posing. Use
    // complete padded bounds, independent of camera direction or visibility.
    const auto casters = casting_avatars();
    if (llproxy::enabled()) llproxy::pass.prepare(frame,casters);
    std::vector<Aabb> avatar_boxes, own_boxes;
    for (const AvatarCaster& c : casters)
        (c.own ? own_boxes : avatar_boxes).push_back(c.box);

    // The lamps' poses, this frame's: from the lamp alone (never the camera). This is what a static scene still costs per frame:
    // one read of every lamp's spot parameters and pose (the pose-change detection). A tile's interior volume is built only when its
    // lamp's pose changed (or agent space was shifted, which moves every volume), and the change index is rebuilt only on a frame
    // with dirty boxes, below. The camera's POSITION enters here and nowhere else: it picks each tile's size (cellWanted: its distance
    // to the tile's volume), never what the tile holds.
    const U32 shifts = LLShadowDirtyFeed::shifts();
    const bool shifted = shifts != mShiftsSeen;
    mShiftsSeen = shifts;
    const LLVector3 cam_origin = camera.getOrigin();
    const F32 cam_point[3] = { cam_origin.mV[VX], cam_origin.mV[VY], cam_origin.mV[VZ] };
    const F64 now_s = LLTimer::getTotalSeconds();
    std::vector<const LLViewerObject*> lamp_roots; // the lamps' own linksets: fixtures, their changes always push (llshadowdirtyfeed)
    U32 lamp_read = 0;
    bool lamp_ok = false;
    SpotGeom lamp_g;
    Pose lamp_pose;
    // the lamp's sizing inputs, read once per lamp with its geometry (every cell of a lamp shares them: the grid is the lamp's)
    F32 lamp_far_clip = 0.f;
    F32 lamp_dist = 0.f;
    float lamp_origin[3] = {};
    float lamp_fwd[3] = {};
    double lamp_tan_w = 0.0;
    LLVector3 lamp_center;
    Pyramid lamp_beam{};
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector sweep"); // <Vulkanstorm> hotfix: where the per-frame update spends its time
        for (auto& entry : mRecords)
        {
            Record& rec = entry.second;
            rec.receiver.update(false, now_s);
            // the lamp's geometry and pose are read once for its tiles (they are consecutive: the key is lamp << 4 | cell)
            if (lamp_read != rec.lamp)
            {
                lamp_read = rec.lamp;
                if (LLViewerObject* lamp = rec.drawable.notNull() ? rec.drawable->getVObj().get() : nullptr)
                {
                    LLViewerObject* lamp_root = lamp->getRootEdit();
                    lamp_roots.push_back(lamp_root ? lamp_root : lamp);
                }
                lamp_ok = read_spot(rec.drawable, lamp_g);
                if (lamp_ok)
                {
                    lamp_pose = light_pose(lamp_g, rec.drawable);
                    lamp_far_clip = lamp_g.dist + lamp_g.radius * 1.5f; // spot_matrices' far plane
                    if (scheduled && (!own_boxes.empty() || mPages))
                    {
                        lamp_center = rec.drawable->getPositionAgent();
                        if (!lamp_g.isPoint) lamp_beam = light_volume(lamp_g, lamp_far_clip);
                    }
                    // Distance from the camera to the lamp origin (with a 3 m full-detail halo) rather than subtracting
                    // the full light radius, so wide-radius lamps in other rooms scale down and leave atlas budget for the room you are in.
                    lamp_dist = llmax(0.f, (lamp_g.origin - cam_origin).magVec() - 3.0f);
                    // the lamp's axial direction and the cell's wider axis: the camera's sizing input below
                    LLVector3 fwd(0.f, 0.f, -1.f);
                    fwd *= lamp_g.rot;
                    lamp_origin[0] = lamp_g.origin.mV[VX]; lamp_origin[1] = lamp_g.origin.mV[VY]; lamp_origin[2] = lamp_g.origin.mV[VZ];
                    lamp_fwd[0] = fwd.mV[VX]; lamp_fwd[1] = fwd.mV[VY]; lamp_fwd[2] = fwd.mV[VZ];
                    if (rec.grid.cells())
                    {
                        // Cube-face wide projectors & point lights have exact 90-degree faces (tan_w = 2.0)
                        lamp_tan_w = 2.0;
                    }
                    else
                    {
                        const double ty = std::tan(0.5 * double(lamp_g.fov));
                        const double tx = ty * double(lamp_g.scale.mV[VX] / lamp_g.scale.mV[VY]);
                        lamp_tan_w = std::max(2.0 * tx, 2.0 * ty);
                    }
                }
            }
            const SpotGeom& g = lamp_g;
            if (!lamp_ok)
            {
                rec.prevPoseValid = false;
                rec.volumeValid = false;
                continue;
            }
            rec.curPose = lamp_pose;
            rec.lampMoving = rec.prevPoseValid && poseChanged(rec.prevPose, rec.curPose);
            rec.prevPose = rec.curPose;
            rec.prevPoseValid = true;
            rec.poseStale = rec.drawn.valid && poseChanged(rec.drawnPose, rec.curPose);
            const F32 far_clip = lamp_far_clip;
            if (shifted || !rec.volumeValid || poseChanged(rec.volumePose, rec.curPose))
            {
                rec.core = cell_volume(g, far_clip, rec.grid, rec.ci, rec.cj, 0, false);
                rec.volumeNc = 0; // the tile's own volume (with its guard) is built below, at the tile's size
                rec.volumePose = rec.curPose;
                rec.volumeValid = true;
            }
            if (scheduled && std::any_of(own_boxes.begin(), own_boxes.end(), [&](const Aabb& b) {
                    return llshadowreceiver::reaches(b, lamp_center.mV, g.radius * 1.5f,
                                                     rec.core, g.isPoint ? nullptr : &lamp_beam);
                }))
                rec.receiver.update(true, now_s);
            if (mPages)
            {
                // Include guard-only intersections. A shadow cast onto the
                // next face can contribute through the softened edge.
                rec.wantsPage = g.isPoint || rec.receiver.retained;
                if (!rec.wantsPage)
                {
                    const auto guarded = cell_volume(g,far_clip,rec.grid,rec.ci,rec.cj,
                                                      llshadowpages::interior+2*rec.grid.guard(),true);
                    auto touches = [&](const Aabb& b) {
                        return llshadowreceiver::reaches(b,lamp_center.mV,g.radius*1.5f,guarded,&lamp_beam);
                    };
                    rec.wantsPage = std::any_of(avatar_boxes.begin(),avatar_boxes.end(),touches) ||
                                    std::any_of(own_boxes.begin(),own_boxes.end(),touches);
                }
            }
            // Frustum sizing remains available to ordinary projector cells.
            rec.cellDist = pyramidDistance(rec.core, cam_point);
            F32 face_dist = lamp_dist;
            bool in_frustum = true;
            if (rec.grid.cells())
            {
                LLVector4a fcenter(0.5f * (rec.core.bounds.lo[0] + rec.core.bounds.hi[0]),
                                   0.5f * (rec.core.bounds.lo[1] + rec.core.bounds.hi[1]),
                                   0.5f * (rec.core.bounds.lo[2] + rec.core.bounds.hi[2]));
                LLVector4a fext(0.5f * (rec.core.bounds.hi[0] - rec.core.bounds.lo[0]),
                                0.5f * (rec.core.bounds.hi[1] - rec.core.bounds.lo[1]),
                                0.5f * (rec.core.bounds.hi[2] - rec.core.bounds.lo[2]));
                in_frustum = (camera.AABBInFrustumNoFarClip(fcenter, fext) != 0);
                if (!in_frustum)
                {
                    face_dist = lamp_dist + 18.f;
                }
            }
            rec.inFrustum = in_frustum;
            const double lamp_w_ref = std::min(1.5 * double(g.radius), kRefMaxM);
            double wanted_sz = cellWanted(lamp_tan_w, lamp_w_ref, double(face_dist), rec.grid.guard());
            if (g.isPoint && !scheduled)
            {
                const double pt_cap = !in_frustum ? 128.0
                                    : (lamp_dist <= 12.f ? 512.0 : (lamp_dist <= 28.f ? 256.0 : 128.0));
                wanted_sz = std::min(wanted_sz, pt_cap);
            }
            rec.hyst.update(wanted_sz, now_s);
            rec.base = g.isPoint && scheduled ? llshadowpages::interior : rec.hyst.size();
            if (rec.grid.cells())
            {
                rec.camDist = rec.cellDist; // the order of service: the nearest cells first (a single tile keeps the lamp sphere's distance, set in updateLightSet)
            }
        }
    }
    LLShadowDirtyFeed::setLampRoots(LLShadowDirtyFeed::Owner::Projectors, lamp_roots);

    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector layout"); // <Vulkanstorm> hotfix
        layoutChanged();
        // the volume of each tile as it is drawn (a cell's frustum is widened by its guard in texels, so its world width follows its size)
        for (auto& entry : mRecords)
        {
            Record& rec = entry.second;
            const U32 nc = rec.placed ? grid.width(rec) : desiredSize(rec);
            if (rec.volumeValid && rec.volumeNc != nc)
            {
                SpotGeom g;
                if (read_spot(rec.drawable, g))
                {
                    F32 far_clip = g.dist + g.radius * 1.5f;
                    rec.volume = cell_volume(g, far_clip, rec.grid, rec.ci, rec.cj, nc, true);
                    rec.volumeNc = nc;
                }
            }
        }
    }

    // which drawn tiles a change touched (the first cause that made a tile stale is kept until it is drawn); the index is lazy:
    // built only when boxes arrived or the list says "everything"
    if (!boxes.empty() || everything || (mPages && !motion.discarded.empty()))
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector index"); // <Vulkanstorm> hotfix
        std::vector<TileVolume> volumes;
        volumes.reserve(mRecords.size());
        for (auto& entry : mRecords)
        {
            const Record& rec = entry.second;
            if (rec.placed && rec.drawnFrame != 0 && rec.volumeValid && !rec.pending) // a pending tile's hit is discarded below
            {
                TileVolume tv;
                tv.key = rec.key;
                tv.pyramid = rec.volume;
                volumes.push_back(tv);
            }
        }
        mIndex.rebuild(volumes);
        std::vector<Hit> hits;
        mIndex.apply(boxes, everything, hits);
        // Same initial volumes and all real events. Count the extra tile
        // invalidations the redundant notifications would have requested.
        // These are potential invalidations, not measured saved draws.
        if (mPages && !motion.discarded.empty())
        {
            std::vector<Hit> redundant;
            mIndex.apply(motion.discarded,false,redundant);
            std::set<U32> real;
            for (const auto& h:hits) real.insert(h.key);
            for (const auto& h:redundant)
            {
                if (real.count(h.key)) ++mPages->motion.overlapped;
                else ++mPages->motion.possible;
            }
        }
        for (const Hit& hit : hits)
        {
            auto it = mRecords.find(hit.key);
            if (it != mRecords.end() && !it->second.pending)
            {
                it->second.pending = true;
                it->second.pendingCause = hit.cause;
                it->second.pendingSource = hit.source;
                it->second.dirtyFrame = frame;
                it->second.dirtyTime = LLTimer::getTotalSeconds();
            }
        }
    }

    // The avatars of the dynamic layer (P4), by position alone: every avatar that casts, wherever the camera looks. An avatar is paired
    // with every lamp whose volume its extents touch; the pairing reads neither the camera's view, nor the avatar's visibility, nor its
    // impostor flag (isVisible and isImpostor are the camera's: an avatar behind the camera, or one drawn as an impostor, still casts).
    // The camera's POSITION only orders the faces (below), and faceAvatars reads isImpostor() only to size the footprint (an impostor's
    // extents are stale, so it copies the whole tile). A jelly doll, an invisible or a too slow avatar and a UI avatar are not drawn by
    // the avatar pool either.
    const F32 camera_pos[3] = { camera.getOrigin().mV[VX], camera.getOrigin().mV[VY], camera.getOrigin().mV[VZ] };
    CasterScope caster_scope(scheduled ? &casters : nullptr);

    // the work list: the verdict of every placed tile (llprojectorpool::classifyTile). A static scene has none.
    std::vector<StaticItem> static_items;
    std::vector<DynamicItem> dynamic_items;
    std::set<U32> own_faces;           // selection exempts these, execution still applies the own-avatar cap
    std::vector<U32> overlap, denied;
    struct OverlayFace { Record* tile; bool resident; };
    std::vector<OverlayFace> overlay_faces; // ordered by lamp, borrowed for this update only
    std::vector<U32> point_repairs;
    std::vector<U32> projector_transfers;
    bool wide_due = false;
    std::set<U32> layer_only;          // the dynamic items that are an avatar layer alone (the others redraw the whole tile)
    std::set<U32> avatar_static_own;   // static-pending tiles holding the own avatar: update L even when static render waits
    std::set<U32> avatar_static_other; // static-pending tiles holding other avatars: update L while budget remains
    std::vector<std::pair<F32, U32>> never_drawn_tiles; // newly added / never-drawn tiles (sorted nearest-first for immediate initial fill)
    mLightsWithoutTile = 0;
    mPendingTiles = 0;
    mAvatarTiles = 0;
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector classify"); // <Vulkanstorm> hotfix: where the per-frame update spends its time
        // the avatar boxes that can touch the current lamp's tiles (its records are consecutive): the pairing below tests only these
        std::vector<Aabb> run_own, run_avatars;
        U32 run_lamp = 0;
        bool run_open = false;
        for (auto entry = mRecords.begin(); entry != mRecords.end(); ++entry)
        {
            Record& rec = entry->second;
            if (!run_open || rec.lamp != run_lamp)
            {
                run_open = true;
                run_lamp = rec.lamp;
                BoxFilter filter;
                for (auto next = entry; next != mRecords.end() && next->second.lamp == run_lamp; ++next)
                {
                    if (next->second.placed)
                    {
                        filter.add(next->second.volume.bounds);
                    }
                }
                filter.select(own_boxes, run_own);
                filter.select(avatar_boxes, run_avatars);
            }
            const bool repairGrid = grid.requireRepair(rec);
            // Count unavailable point faces after the mandatory fills below.
            if (rec.drawnFrame == 0 && !(rec.placed && llpointgrid::point(rec.grid)))
            {
                ++mLightsWithoutTile;
            }
            if (!rec.placed)
            {
                continue;
            }
            rec.avatarCount = 0;
            rec.avatarDist = std::numeric_limits<F32>::infinity();
            bool holds_own = false;
            for (const Aabb& b : run_own)
            {
                if (intersects(rec.volume, b))
                {
                    ++rec.avatarCount;
                    holds_own = true; // every tile or cell the own avatar overlaps updates every frame so the shadow never stutters across cell seams
                }
            }
            for (const Aabb& b : run_avatars)
            {
                if (intersects(rec.volume, b))
                {
                    ++rec.avatarCount; // also for a tile about to be drawn the first time: its picture holds the avatar
                    // the order of the face's service: the camera POSITION's distance to its nearest other avatar (never the view direction)
                    rec.avatarDist = std::min(rec.avatarDist, pointBoxDistance(camera_pos, b));
                }
            }
            if (rec.avatarCount == 0)
            {
                rec.avatarDist = 0.f; // the avatar left: this face only restores L from S, which is cheap and first
            }
            rec.holdsAvatar = rec.avatarCount > 0;
            if (scheduled && !llproxy::enabled() && (rec.holdsAvatar || rec.avatarInLayer))
                overlay_faces.push_back({&rec,rec.avatarInLayer});
            if (probe.enabled)
            {
                const auto prior=probe.history.find(rec.key);
                const bool leaving=probe.whole && prior!=probe.history.end() &&
                    prior->second.self && prior->second.frame==rec.layerFrame;
                if (holds_own || leaving) overlap.push_back(rec.key);
            }
            mAvatarTiles += rec.holdsAvatar ? 1 : 0;
            mPendingTiles += rec.pending ? 1 : 0;

            const bool refreshPose = scheduled && rec.volumeValid && (rec.poseStale || rec.lampMoving);
            if (scheduled && rec.grid.gu == 5 && (refreshPose || !llpointgrid::ready(rec)))
                wide_due = true;
            if (llpointgrid::beginRepair(rec,refreshPose))
            {
                probe.history.erase(rec.key);
                point_repairs.push_back(rec.key);
                continue; // no budgeted work or layer can use an uninitialized slot
            }
            if (repairGrid || (mPages && !rec.drawnFrame && (rec.lowres || mPages->outside(rec.rect))))
            {
                // A projector changing owners must have a fresh fixed layer
                // even on the first frame after the last avatar departs. A
                // discarded producer also needs this on dense-only devices.
                projector_transfers.push_back(rec.key);
                continue;
            }

            TileFacts facts;
            facts.never_drawn = rec.drawnFrame == 0;
            facts.pending = rec.pending;
            facts.pending_cause = rec.pendingCause;
            facts.pose_stale = rec.poseStale;
            facts.lamp_moving = rec.lampMoving;
            facts.lowres = rec.lowres;
            facts.holds_avatar = rec.holdsAvatar;
            facts.avatar_in_layer = rec.avatarInLayer;
            const TileVerdict verdict = classifyTile(facts);
            if (!verdict.needs_render && !verdict.needs_layer)
            {
                continue;
            }
            rec.verdictCause = verdict.cause; // read by this frame's pick (renderTile) only
            // the prediction of a full render: the fixed layer, plus the avatar layer when an avatar is in the light
            const F32 full_ms = rec.lastCpuMs + (rec.holdsAvatar ? rec.lastAvatarMs : 0.f);
            if (verdict.needs_layer)
            {
                if (scheduled) continue;
                DynamicItem item;
                item.key = rec.key;
                item.avatar = true;
                item.age_frames = frame - rec.layerFrame; // the lag of the avatar in this tile: frames since its layer was last drawn
                item.cam_dist = rec.avatarDist;
                item.last_cpu_ms = rec.holdsAvatar ? rec.lastAvatarMs : 0.f; // a face that only restores L from S costs the floor
                item.avatar_draws = rec.avatarCount;
                item.layer = true;
                const bool visible_own = holds_own && rec.inFrustum;
                item.own = visible_own;
                if (visible_own)
                {
                    own_faces.insert(rec.key);
                }
                dynamic_items.push_back(item);
                layer_only.insert(rec.key);
            }
            else if (verdict.dynamic)
            {
                DynamicItem item;
                item.key = rec.key;
                item.avatar = !scheduled && rec.holdsAvatar;
                item.age_frames = frame - rec.drawnFrame;
                item.cam_dist = rec.camDist;
                item.last_cpu_ms = scheduled ? rec.lastCpuMs : full_ms;
                item.avatar_draws = scheduled ? 0u : rec.avatarCount;
                dynamic_items.push_back(item);
            }
            else
            {
                StaticItem item;
                item.key = rec.key;
                item.never_drawn = rec.drawnFrame == 0;
                item.pending = true;
                item.cam_dist = rec.camDist;
                item.last_cpu_ms = scheduled ? rec.lastCpuMs : full_ms;
                item.avatar_draws = !scheduled && rec.holdsAvatar ? std::min<U32>(rec.avatarCount, kAvatarDrawsMax) : 0u;
                // the order of service: how long the tile has been waiting: frames since the first change that touched it, or, for a
                // tile whose only cause is its lamp's pose or a resize (no box), frames since it was drawn, so it cannot starve
                // behind tiles with dirty boxes
                item.age_frames = rec.dirtyFrame && frame >= rec.dirtyFrame ? frame - rec.dirtyFrame
                                  : (rec.drawnFrame && frame >= rec.drawnFrame ? frame - rec.drawnFrame : 0u);
                static_items.push_back(item);
                if (item.never_drawn)
                {
                    never_drawn_tiles.emplace_back(rec.camDist, rec.key);
                }
                if (!scheduled && rec.drawn.valid && (rec.holdsAvatar || rec.avatarInLayer))
                {
                    (holds_own ? avatar_static_own : avatar_static_other).insert(rec.key);
                }
            }
        }
    }
    // The budget: one CPU cap for the frame's tile work of every cache together (llprojectorpool::kFrameCapMs, split by
    // selectFrame: the dynamic layer first, up to kDynamicCapMs, the static tiles in what is left). The measured cost of a tile only
    // predicts how many fit; it does not set the budget. What an earlier cache spent in this frame is already off the cap.
    const FrameLedger& ledger = frameLedger();
    FramePicks picks;
    {
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("projector select"); // <Vulkanstorm> hotfix
        picks = selectFrame(static_items, dynamic_items, ledger.left(kFrameCapMs), kAvatarDrawsMax, ledger.untouched());
    }
    if (picks.fixed.empty() && picks.dynamic.empty() && avatar_static_own.empty() && never_drawn_tiles.empty() &&
        overlap.empty() && overlay_faces.empty() && point_repairs.empty() && projector_transfers.empty() && !wide_due)
    {
        if (scheduled) render_extract::endOverlay({});
        if (probe.enabled) probe.due = probe.ran = probe.skipped = probe.waiting = 0;
        probe.elapsed = 0;
        return;
    }

    // one save and one restore of the GL state for the frame's tile renders (the last scope of the frame restores it)
    LLLocalShadowGL::Scope gl_scope;

    // L is a lighting unit's texture until the next lookup binds it again: not while it is written
    for (U32 unit = 0; unit < LL_NUM_TEXTURE_LAYERS; ++unit)
    {
        LLTexUnit* tex_unit = gGL.getTexUnit(unit);
        if (tex_unit && (tex_unit->getCurrTexture() == mAtlasL || (mTransAtlasL && tex_unit->getCurrTexture() == mTransAtlasL)))
        {
            tex_unit->unbind(tex_unit->getCurrType());
        }
    }

    // the in-frame caps: a pick runs only while the measured time of the frame is inside the shared cap and, for the dynamic list,
    // inside its own share. The one exemption: the first pick of the frame when nothing else rendered this frame (no earlier cache,
    // no dynamic pick): the selection kept it inside the cap, or it is the progress pick (mayRunPick)
    bool only_own = true; // the dynamic picks that ran before a static pick, if all are the own avatar's: the progress head runs beside them
    for (U32 pk : picks.dynamic)
    {
        only_own = only_own && own_faces.count(unpackKey(pk)) > 0;
    }
    const bool alone = ledger.untouched() && only_own;
    const F32 dynamic_share = dynamicShareMs(!static_items.empty(), kFrameCapMs); // the whole cap when no static tile waits
    // <Vulkanstorm> Cap own-avatar projector updates in dense multi-lamp venues so overlapping wide lamps
    // cannot trigger 100+ renderShadow() calls/frame; allow up to 24 visible tiles / 4.5 ms so indoor multi-lamp
    // rooms (projectors + point lights) track own-avatar movement every frame while dense 60-avatar venues stay bounded.
    U32 own_count = 0u;
    F32 own_budget_ms = 0.f;
    // </Vulkanstorm>
    std::set<U32> ran_fixed;
    auto& totals = mWork.totals;
    if (scheduled)
    {
        totals.boxes += boxes.size();
        totals.global += everything;
        for (const auto& entry:mRecords)
        {
            const auto& r = entry.second;
            totals.hits += r.pending && r.dirtyFrame==frame;
            totals.active += r.receiver.active;
            totals.retained += r.receiver.retained;
            if (!r.receiver.retained) continue;
            const U64 normal = levelSize(r.base,mLevel.level());
            const U64 actual = r.placed ? r.rect.size : 0;
            // Count the grid available to the receiver before this update.
            // Growth can reserve more storage than the last completed draw.
            const U64 sampled = grid.applies(r) ? (grid.ready(r) ? grid.width(r) : 0) : actual;
            totals.under += r.receiver.active && (!sampled || sampled < r.receiver.target);
            if (actual > normal)
            {
                ++totals.promoted;
                totals.extra += actual*actual - normal*normal;
            }
        }
        mWork.start();
    }
    // Record a fixed pass exactly once, in the phase that actually ran it.
    // An earlier change may still be pending when a later repair wins.
    auto fixed = [&](Record& r, Cause cause, bool moving, llshadowcost::Stage stage) {
        const auto source = r.pending ? r.pendingSource : DirtySource::Unknown;
        const Cause first = r.pending ? r.pendingCause : cause;
        const bool repeat = r.lastFixed && r.lastFixed+1==frame;
        const U32 prior = mLastFrameRenders;
        const bool firstGrid = grid.applies(r) && !r.drawnFrame;
        renderTile(r,cause,moving);
        if (!scheduled) return;
        if (mLastFrameRenders==prior) { ++totals.failed; return; }
        if (firstGrid && grid.ready(r)) --mLightsWithoutTile;
        r.lastFixed = frame;
        totals.draw(stage,r.kind(),first,source,repeat,r.lastCpuMs);
    };
    auto run = [&](const std::vector<U32>& packed, bool dynamic) {
        F32 own_ms = 0.f;
        bool first_pick = true;
        for (U32 pk : packed)
        {
            const U32 key = unpackKey(pk);
            const bool own = dynamic && own_faces.count(key) > 0; // the own avatar's face: prioritized up to kOwnAvatarCapMs / kOwnAvatarMaxTiles
            if (own && ownBudgetSpent(own_count, own_budget_ms))
            {
                if (probe.enabled) denied.push_back(key);
                continue;
            }
            if (!mayRunPick(ledger.left(kFrameCapMs), dynamic, first_pick, alone, own) || (!first_pick && dynamic && !own && own_ms >= dynamic_share))
            {
                break;
            }
            auto it = mRecords.find(key);
            if (it != mRecords.end() && it->second.placed)
            {
                const F32 before = mLastFrameRenderMs;
                if (layer_only.count(key))
                {
                    renderLayer(it->second);
                }
                else
                {
                    fixed(it->second, it->second.verdictCause, dynamic, llshadowcost::Budget);
                    if (!dynamic)
                    {
                        ran_fixed.insert(key);
                    }
                }
                const F32 elapsed = mLastFrameRenderMs - before;
                own_ms += elapsed;
                if (own)
                {
                    ++own_count;
                    own_budget_ms += elapsed;
                }
                first_pick = false;
            }
        }
    };
    run(picks.dynamic, true);
    run(picks.fixed, false);
    if (scheduled) mWork.stamp(llshadowcost::Budget);
    // Fill newly turned-on / never-drawn projector tiles immediately (bounded per frame so zone entry cannot stall),
    // preventing a newly lit lamp from flashing unshadowed or half-shadowed across cells while waiting on kFrameCapMs.
    if (!never_drawn_tiles.empty())
    {
        std::sort(never_drawn_tiles.begin(), never_drawn_tiles.end());
        constexpr F32 kNewTileBurstMs = 4.0f;
        constexpr U32 kNewTileBurstMax = 8u;
        F32 burst_ms = 0.f;
        U32 burst_count = 0u;
        for (const auto& entry : never_drawn_tiles)
        {
            const U32 key = entry.second;
            if (ran_fixed.count(key))
            {
                continue;
            }
            if (burst_count >= kNewTileBurstMax || (burst_count > 0u && burst_ms >= kNewTileBurstMs))
            {
                break;
            }
            auto it = mRecords.find(key);
            if (it != mRecords.end() && it->second.placed && it->second.drawnFrame == 0)
            {
                const F32 before = mLastFrameRenderMs;
                fixed(it->second, Cause::New, false, llshadowcost::Burst);
                ran_fixed.insert(key);
                burst_ms += mLastFrameRenderMs - before;
                ++burst_count;
            }
        }
    }
    // Keep the avatar layer fluid even when static tiles wait behind dirty boxes or a pending resize,
    // round-robining oldest-drawn / nearest tiles within the shared own-avatar frame cap.
    if (!avatar_static_own.empty() && (own_count == 0u || (own_count < kOwnAvatarMaxTiles && own_budget_ms < kOwnAvatarCapMs)))
    {
        struct OwnStaticEntry { U32 layer_frame; F32 cam_dist; U32 key; };
        std::vector<OwnStaticEntry> own_static_order;
        own_static_order.reserve(avatar_static_own.size());
        for (U32 key : avatar_static_own)
        {
            if (ran_fixed.count(key))
            {
                continue;
            }
            auto it = mRecords.find(key);
            if (it != mRecords.end() && it->second.placed && it->second.drawn.valid)
            {
                own_static_order.push_back({ it->second.layerFrame, it->second.camDist, key });
            }
        }
        std::sort(own_static_order.begin(), own_static_order.end(),
                  [](const OwnStaticEntry& a, const OwnStaticEntry& b) {
                      if (a.layer_frame != b.layer_frame) return a.layer_frame < b.layer_frame;
                      return a.cam_dist < b.cam_dist;
                  });
        for (const OwnStaticEntry& e : own_static_order)
        {
            if (ownBudgetSpent(own_count, own_budget_ms))
            {
                break;
            }
            auto it = mRecords.find(e.key);
            if (it != mRecords.end() && it->second.placed && it->second.drawn.valid)
            {
                const F32 before = mLastFrameRenderMs;
                renderLayer(it->second);
                ++own_count;
                own_budget_ms += mLastFrameRenderMs - before;
            }
        }
    }
    for (U32 key : avatar_static_other)
    {
        if (ledger.left(kFrameCapMs) <= 0.f)
        {
            break;
        }
        if (ran_fixed.count(key))
        {
            continue;
        }
        auto it = mRecords.find(key);
        if (it != mRecords.end() && it->second.placed && it->second.drawn.valid)
        {
            renderLayer(it->second);
        }
    }

    // First fills, resizes and pose repairs are mandatory even on faces with no
    // avatars. Charge the real work after the existing budgeted picks, and
    // finish before current-pose grouping and the independent reference.
    // A failed fill remains unavailable and will be tried next update.
    if (scheduled) mWork.stamp(llshadowcost::Burst);
    const F64 repair_start = point_repairs.empty() ? 0. : F64(LLTimer::getTotalSeconds());
    U32 failed_repairs = 0;
    for (const U32 key : point_repairs)
    {
        const auto it = mRecords.find(key);
        if (it == mRecords.end()) { ++failed_repairs; continue; }
        Record& rec = it->second;
        fixed(rec, rec.verdictCause, false, llshadowcost::Cube);
        if (!llpointgrid::ready(rec)) { ++mLightsWithoutTile; ++failed_repairs; }
    }
    if (!point_repairs.empty() && scheduled)
        render_extract::pointRepairs(U32(point_repairs.size()),failed_repairs,
                                     (LLTimer::getTotalSeconds()-repair_start)*1000.);
    if (failed_repairs)
        LL_WARNS_ONCE("ProjectorShadows") << "Point shadow repair failed, face withheld" << LL_ENDL;

    llshadowadmission::Stats overlay;
    if (scheduled)
    {
        mWork.stamp(llshadowcost::Cube);
        for (const auto key : projector_transfers)
        {
            auto& r = mRecords.at(key);
            fixed(r,grid.applies(r) && r.lowres ? Cause::Lowres : Cause::New,false,llshadowcost::Base);
            if (grid.applies(r) && !grid.ready(r))
                LL_WARNS_ONCE("ProjectorShadows") << "Projector grid repair failed, retrying before publication" << LL_ENDL;
        }
        // A dynamic group cannot be assembled on a missing or obsolete
        // base. Finish every affected fixed layer before publishing any pose.
        for (const auto& saved:overlay_faces)
        {
            auto& r=*saved.tile;
            if (llpointgrid::point(r.grid) && !llpointgrid::ready(r)) continue;
            if (r.volumeValid && (!r.drawnFrame || !r.drawn.valid || r.pending || r.lowres ||
                                  poseChanged(r.drawnPose,r.curPose)))
                fixed(r,r.verdictCause,false,llshadowcost::Base);
        }
        // A budget pick or a required base above can advance only one side
        // of a moving projector. Complete the other sides before composing
        // ANY dynamic geometry. A later fixed render would erase that layer.
        const auto group_start = LLTimer::getTotalSeconds();
        const auto groups = llprojectorgroup::finish(mRecords, [&](Record& r) {
            fixed(r, r.drawnFrame ? Cause::Lamp : Cause::New, false, llshadowcost::Base);
        });
        if (groups.incomplete)
            LL_WARNS_ONCE("ProjectorShadows") << "Wide projector pose repair unavailable" << LL_ENDL;
        if (totals.frames == 64)
        {
            // One update sampled at the end of the meter block, no light identifiers.
            LL_INFOS("ProjectorShadows") << "WidePoseSampleV1 active=" << groups.active
                << " deferred=" << groups.deferred << " partial=" << groups.partial
                << " repairs=" << groups.repairs << " incomplete=" << groups.incomplete
                << " cpuMs=" << (LLTimer::getTotalSeconds()-group_start)*1000. << LL_ENDL;
        }
        mWork.stamp(llshadowcost::Base);
        LL_PROFILE_ZONE_NAMED_CATEGORY_PIPELINE("current pose shadow groups");
        LL_PROFILE_GPU_ZONE("current pose shadow groups");
        render_extract::beginOverlay();
        llshadowreuse::Overlay reuse(mPages ? &mPages->ranges : nullptr);
        const F64 start=LLTimer::getTotalSeconds();
        const auto elapsed=[start] { return F32((LLTimer::getTotalSeconds()-start)*1000.); };
        std::vector<llshadowadmission::Group> work;
        work.reserve(overlay_faces.size());
        SpotGeom geometry;
        F32 self_score=0, world_score=0;
        bool readable=false;
        for (const auto& saved:overlay_faces)
        {
            const auto& r=*saved.tile;
            if (work.empty() || work.back().lamp!=r.lamp)
            {
                auto& group=work.emplace_back();
                group.lamp=r.lamp;
                readable=read_spot(r.drawable,geometry);
                self_score=world_score=0;
                if (readable)
                {
                    auto* volume=r.drawable->getVOVolume();
                    const auto center=r.drawable->getPositionAgent();
                    const auto color=volume->getLightLinearColor();
                    const F32 peak=std::max({color.mV[0],color.mV[1],color.mV[2]});
                    const F32 range=1.5f*geometry.radius;
                    const F32 falloff=volume->getLightFalloff(0.5f);
                    // This is a priority estimate, never a caster rejection.
                    // A projector's side faces extend outside its authored beam.
                    const Pyramid beam=geometry.isPoint ? Pyramid{} : light_volume(geometry,geometry.dist+range);
                    for (const auto& box:own_boxes)
                    {
                        if (!geometry.isPoint && !intersects(beam,box)) continue;
                        Aabb actual=box;
                        for (int axis=0;axis<3;++axis) { actual.lo[axis]+=.5f; actual.hi[axis]-=.5f; }
                        const bool direct=pointBoxDistance(center.mV,actual)<range &&
                                          (geometry.isPoint || intersects(beam,actual));
                        const F32 energy=llshadowadmission::energy(peak,range,pointBoxDistance(center.mV,box),falloff);
                        self_score=std::max(self_score,energy*(direct?1.f:.25f));
                    }
                    world_score=peak/(1.f+(center-camera.getOrigin()).magVecSquared());
                }
            }
            auto& g=work.back();
            g.resident=g.resident || saved.resident;
            const U32 bit=1u<<r.cell;
            if (r.avatarInLayer) g.previous|=bit;
            if (!r.holdsAvatar) continue;
            g.requested|=bit;
            g.valid=g.valid && readable && r.volumeValid && llpointgrid::readyForPose(r) &&
                    !poseChanged(r.drawnPose,r.curPose);
            g.casters+=r.avatarCount;
            g.prediction+=r.lastAvatarMs>0.f ? std::max(.04f,r.lastAvatarMs) : .15f;
            const bool self=std::any_of(own_boxes.begin(),own_boxes.end(),
                [&](const Aabb& b) { return intersects(r.volume,b); });
            // Non-self and off-beam casters can still shadow other receivers.
            const float other=world_score*(r.inFrustum?1.f:.25f);
            if (self && self_score>0) g.receiver=true;
            g.score=g.receiver ? self_score : std::max(g.score,other);
        }
        auto forEachFace=[&](U32 lamp,U32 mask,auto op) {
            for (auto it=mRecords.lower_bound(lamp<<4);it!=mRecords.end() && it->second.lamp==lamp;++it)
            {
                auto& r=it->second;
                if ((mask&(1u<<r.cell)) && r.placed) op(r);
            }
        };
        overlay=llshadowadmission::execute(work,policy.budget(),elapsed,[&](const auto& g) {
            U32 completed=0;
            forEachFace(g.lamp,g.requested,[&](Record& r) {
                const F32 before = mLastFrameRenderMs;
                renderLayer(r);
                if (r.layerFrame==frame && r.avatarInLayer && !r.layerRect.empty())
                {
                    completed|=1u<<r.cell;
                    totals.draw(llshadowcost::Pose,r.kind(),Cause::Avatar,DirtySource::Unknown,
                                false,mLastFrameRenderMs-before);
                }
            });
            return completed==g.requested;
        },[&](const auto& g,U32 mask) {
            forEachFace(g.lamp,mask,[&](Record& r) {
                // This copy also clears a departing, resized or rejected
                // caster. Never clear to far depth over a fixed blocker.
                if (!mPages || !mPages->direct(r.rect))
                    copyTile(mAtlasS,r.rect,mAtlasL,r.rect);
                r.avatarInLayer=false;
                r.layerRectValid=true;
                r.layerRect={};
                r.layerFrame=0;
                probe.history.erase(r.key);
            });
        });
        for (const auto& saved:overlay_faces)
            if (saved.tile->avatarInLayer && saved.tile->layerFrame!=frame) ++overlay.stale;
        if (overlay.fallback || overlay.stale)
            LL_WARNS_ONCE("ProjectorShadows") << "Current pose incomplete, fallback faces " << overlay.fallback
                                              << ", stale faces " << overlay.stale << LL_ENDL;
        overlay.cpuMs=elapsed();
        render_extract::endOverlay(overlay);
        totals.stale += overlay.stale;
        totals.fallback += overlay.fallback;
        mWork.stamp(llshadowcost::Pose);
        own_count=overlay.selected;
        own_budget_ms=overlay.cpuMs;
        if (mPages)
        {
            auto& c=mPages->coverage;
            c.peak=std::max(c.peak,mPages->resident());
            for (auto it=mRecords.begin(); it!=mRecords.end(); ++it)
            {
                const auto& r=it->second;
                if (!r.wantsPage) continue;
                ++c.requested;
                c.avatars+=r.holdsAvatar;
                c.dense+=r.placed && !mPages->outside(r.rect);
                c.missing+=!grid.ready(r);
                if (!r.cell && llpointgrid::point(r.grid))
                {
                    ++c.bulbs;
                    c.incomplete+=!llpointgrid::completeCube(it,mRecords.end(),r.lamp);
                }
            }
            if (++c.frames==64)
            {
                auto& motionTotals=mPages->motion;
                LL_INFOS("ProjectorShadows") << "StaticMotionV1 frames=" << c.frames
                    << " examined=" << motionTotals.examined << " paired=" << motionTotals.paired
                    << " valid=" << motionTotals.inspected << " unchanged=" << motionTotals.unchanged
                    << " stationary=" << motionTotals.stable
                    << " uniqueHits=" << motionTotals.possible << " sharedHits=" << motionTotals.overlapped << LL_ENDL;
                motionTotals={};
                auto& m=mPages->ranges.meter;
                LL_INFOS("ProjectorShadows") << "CasterReuseV1 frames=" << c.frames << " draws=" << m.draws
                    << " inputTriangles=" << m.input << " skippedTriangles=" << m.skipped
                    << " omittedDraws=" << m.omitted << " spans=" << m.spans << " fallbackDraws=" << m.fallback
                    << " builds=" << m.builds << " poses=" << m.poses << " hits=" << m.hits
                    << " deferred=" << m.deferred << LL_ENDL;
                m={};
                auto& demand=mPages->demand;
                LL_INFOS("ProjectorShadows") << "ShadowDemandV1 frames=" << c.frames
                    << " faces=" << demand.faces << " beams=" << demand.beams
                    << " rangeBlocks=" << demand.rangeBlocks << " beamBlocks=" << demand.beamBlocks
                    << " joins=" << demand.joins << " duplicateTriangles=" << demand.duplicateTriangles << LL_ENDL;
                demand={};
                LL_INFOS("ProjectorShadows") << "VirtualCoverageV1 frames=" << c.frames << " bulbs=" << c.bulbs
                    << " incomplete=" << c.incomplete << " requested=" << c.requested << " dense=" << c.dense
                    << " missing=" << c.missing << " avatars=" << c.avatars << " peakSlabs=" << c.peak << LL_ENDL;
                if (mPages->single())
                {
                    // Raw driver counters can include other allocations.
                    // Keep them separate from exact logical commitments.
                    GLint available=-1, evictions=-1, evicted=-1;
#if defined(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX)
                    if (gGLManager.mHasNVXGpuMemoryInfo)
                    {
                        glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX,&available);
                        glGetIntegerv(GL_GPU_MEMORY_INFO_EVICTION_COUNT_NVX,&evictions);
                        glGetIntegerv(GL_GPU_MEMORY_INFO_EVICTED_MEMORY_NVX,&evicted);
                    }
#endif
                    LL_INFOS("ProjectorShadows") << "ResidentPagesV1 frames=" << c.frames
                        << " slabs=" << mPages->resident() << " committedBytes=" << mPages->committedBytes()
                        << " nvAvailableKiB=" << available << " nvEvictions=" << evictions
                        << " nvEvictedKiB=" << evicted << LL_ENDL;
                }
                c={};
            }
        }
    }

    // The real work list, ledger, tile ages and live atlas are now final.
    if (mPages && llcomposite::pass.program)
    {
        auto& p=llcomposite::pass;
        p.frame=frame;
        p.people.clear();
        for (const auto& c:casters)
            p.people.push_back({c.avatar->getID(),c.box});
        // The main light pass marks the union of casters for submitted,
        // complete cubes only. Off-camera casters remain in this snapshot.
    }
    if (probe.enabled)
    {
        probe.due = U32(own_faces.size());
        probe.ran = own_count;
        probe.elapsed = own_budget_ms;
        probe.skipped = U32(denied.size());
        probe.waiting = U32(avatar_static_own.size());
        if (probe.whole)
        {
            probe.header.ran=own_count;
            probe.header.elapsed=own_budget_ms;
            probe.header.waiting=scheduled ? overlay.fallback : probe.waiting;
            probe.header.capped=scheduled ? (overlay.byTime+overlay.byCount>0) : ownBudgetSpent(own_count,own_budget_ms);
        }
        if (overlap.empty()) return;
        const U32 extent = mPages ? mPages->side : mAtlasSize;
        const bool fresh = probe.gpu.size != int(extent);
        if (fresh) probe.drain(true);
        if (!probe.gpu.allocate(extent, bool(mPages))) return;
        if (mPages && !mPages->mirror(probe.gpu.atlas,fresh)) return;
        probe.live = mAtlasL;
        llassert(!grid.proxy);
        probe.fixed = mAtlasS;

        if (probe.whole)
        {
            // Copy complete lamp neighbourhoods, including seam taps. Refresh
            // every eligible stale overlap together. Neither joint positions
            // nor the historical ten-light comparison limit select these.
            std::set<U32> lamps;
            for (const auto key : overlap)
            {
                const auto& r=mRecords.at(key);
                if (r.placed && r.drawn.valid && r.drawnFrame && r.volumeValid && r.drawable &&
                    (scheduled ? !poseChanged(r.drawnPose,r.curPose) : !r.poseStale && !r.lampMoving))
                {
                    lamps.insert(r.lamp);
                    probe.compareLamps.insert(r.drawable.get());
                }
            }
            for (const auto& pair:mRecords)
            {
                const auto& r=pair.second;
                if (lamps.count(r.lamp) && r.placed && r.drawn.valid && r.drawnFrame)
                    copyTile(mAtlasL,r.rect,probe.gpu.atlas,r.rect);
            }
            // Recompute the entire placed neighbourhood of each overlapping
            // lamp. This independently covers seam taps and departing faces.
            if (scheduled)
            {
                overlap.clear();
                for (const auto& [key,r]:mRecords)
                    if (r.placed && lamps.count(r.lamp)) overlap.push_back(key);
            }
            for (const auto key:overlap)
            {
                auto& r=mRecords.at(key);
                if (!lamps.count(r.lamp) || !r.placed || !r.drawn.valid || !r.drawnFrame ||
                    !r.volumeValid || (scheduled ? poseChanged(r.drawnPose,r.curPose) : r.poseStale || r.lampMoving)) continue;
                ++probe.header.candidates;
                // Independently redraw even admitted faces for the candidate.
                // A zero-omission display is a real reference control.
                const bool current=r.layerFrame==frame;
                if (!scheduled && current) continue;
                SpotGeom g;
                g.origin=gAgent.getPosAgentFromGlobal(r.drawn.originGlobal);
                g.rot=r.drawn.rot; g.scale=r.drawn.scale; g.fov=r.drawn.fov;
                g.radius=r.drawn.radius; g.dist=r.drawn.dist; g.isPoint=r.drawn.isPoint;
                glm::mat4 view,proj;
                F32 far_clip=0;
                if (r.grid.cells()) cube_face_matrices(g,r.ci,r.rect.size,r.grid.guard(),view,proj,far_clip);
                else spot_matrices(g,view,proj,far_clip);
                const auto face=faceAvatars(r,view,proj,g.origin);
                copyTile(mAtlasS,r.rect,probe.gpu.atlas,r.rect);
                if (!face.rect.empty())
                {
                    probe.replay=true;
                    drawAvatars(r,face,view,proj,g.origin,far_clip);
                    probe.replay=false;
                }
                // The fixed layer alone is correct for an empty, retired face.
                if (!current && (!scheduled || !face.avatars.empty())) ++probe.header.refreshed;
            }
            return;
        }

        // Prefer the face containing the chest, then pelvis and left knee. Test one
        // face per lamp so a difference can be attributed to exactly one layer.
        struct Candidate { U32 key; int hits; float distance; };
        std::vector<Candidate> candidates;
        for (U32 key : overlap)
        {
            const auto& r = mRecords.at(key);
            if (!r.drawn.valid || !r.drawnFrame || !r.volumeValid || r.poseStale || r.lampMoving) continue;
            int hits = 0;
            for (const auto& joint : probe.joints)
            {
                Aabb point;
                std::copy_n(joint.mV, 3, point.lo);
                std::copy_n(joint.mV, 3, point.hi);
                hits = 2*hits + int(intersects(r.core, point));
            }
            if (!hits) continue;
            const float distance = (gAgent.getPosAgentFromGlobal(r.drawn.originGlobal) - probe.joints[0]).length();
            if (std::isfinite(distance)) candidates.push_back({key, hits, distance});
        }
        std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
            if (a.distance != b.distance) return a.distance < b.distance;
            if (a.hits != b.hits) return a.hits > b.hits;
            return a.key < b.key;
        });
        std::set<U32> tested;
        for (const auto& c : candidates)
        {
            if (probe.count == probe.gpu.lamps) break;
            Record& r = mRecords.at(c.key);
            if (tested.count(r.lamp)) continue;
            SpotGeom g;
            g.origin = gAgent.getPosAgentFromGlobal(r.drawn.originGlobal);
            g.rot = r.drawn.rot;
            g.scale = r.drawn.scale;
            g.fov = r.drawn.fov;
            g.radius = r.drawn.radius;
            g.dist = r.drawn.dist;
            g.isPoint = r.drawn.isPoint;
            glm::mat4 view, proj;
            float far_clip = 0;
            if (r.grid.cells()) cube_face_matrices(g, r.ci, r.rect.size, r.grid.guard(), view, proj, far_clip);
            else spot_matrices(g, view, proj, far_clip);
            auto face = faceAvatars(r, view, proj, g.origin);
            if (std::find(face.avatars.begin(), face.avatars.end(), gAgentAvatarp.get()) == face.avatars.end()) continue;
            tested.insert(r.lamp);
            // All neighbours are byte copies of L, including seam taps. Rebuild
            // just this face from S and the current caster list in private storage.
            for (auto it = mRecords.lower_bound(r.lamp << 4); it != mRecords.end() && it->second.lamp == r.lamp; ++it)
            {
                const auto& other = it->second;
                if (other.placed && other.drawn.valid && other.drawnFrame)
                    copyTile(other.key == c.key ? mAtlasS : mAtlasL, other.rect, probe.gpu.atlas, other.rect);
            }
            probe.replay = true;
            drawAvatars(r, face, view, proj, g.origin, far_clip);
            probe.replay = false;
            auto& t = probe.tests[probe.count++];
            t = {};
            t.drawable = r.drawable.get();
            t.lamp = r.lamp;
            t.face = r.cell;
            t.size = grid.width(r);
            t.age = frame - r.layerFrame;
            t.distance = c.distance;
            t.point = g.isPoint;
            t.current = U32(face.avatars.size());
            const auto last = probe.history.find(c.key);
            if (last != probe.history.end() && last->second.frame == r.layerFrame && last->second.self)
            {
                t.previous = last->second.count;
                t.moved = (last->second.pelvis - probe.joints[1]).length();
            }
            const bool capped = std::find(denied.begin(), denied.end(), c.key) != denied.end();
            t.cause = !t.age ? "current" : capped ? (own_count >= kOwnAvatarMaxTiles ? "tiles" : "time") :
                      avatar_static_own.count(c.key) ? "static_wait" : !r.inFrustum ? "frustum" : "other";
        }
    }
}

void LLProjectorShadows::setupLight(LLGLSLShader& shader, LLDrawable* light)
{
    const llprojectorgrid::Policy producer{llproxy::enabled()};
    if (producer.proxy) llproxy::pass.reset(shader.mProgramObject);
    auto& composite=llcomposite::pass;
    const bool ground=!producer.proxy && composite.available && &shader==&gDeferredLightProgram &&
        composite.program==shader.mProgramObject && composite.frame==LLFrameTimer::getFrameCount();
    if (ground) glProgramUniform1f(composite.program,composite.height,0.f);
    // the lamp's tiles: its one tile, or its cells. The lookup matrix is one per lamp, built from the pose of the most recently drawn
    // tile; a cell drawn from another pose (the lamp moved since) reads as not drawn until it is drawn again (lit, no shadow), so that
    // no lookup mixes two poses.
    const Record* ref = nullptr;
    std::array<const Record*, kMaxCells> cell_rec{};
    U32 required = 0;
    auto key = mKeyOf.find(light);
    if (key != mKeyOf.end())
    {
        // the lamp's records are consecutive in the map (key = lamp << 4 | cell): the one tile's lamp has one, a wide lamp's has its cells
        for (auto it = mRecords.lower_bound(key->second << 4); it != mRecords.end() && (it->first >> 4) == key->second; ++it)
        {
            const U32 cell = it->first & 15u;
            const Record& r = it->second;
            required |= 1u << cell;
            if (!(active() && producer.ready(r)))
            {
                continue;
            }
            cell_rec[cell] = &r;
            if (!ref || r.drawnFrame > ref->drawnFrame)
            {
                ref = &r;
            }
        }
    }
    // A failed side must never leave a lit wedge between active faces.
    // Withhold both fixed and proxy lookups until the whole lamp is ready.
    if (ref && !producer.complete(*ref,cell_rec,required))
    {
        LL_WARNS_ONCE("ProjectorShadows") << "Incomplete projector grid, whole shadow withheld" << LL_ENDL;
        ref = nullptr;
    }
    // a light with no drawn tile has no lookup (proj_shadow_idx -1): it is lit without a shadow until its first render
    const bool has_tile = ref && (!ref->drawn.isPoint || hasPointShadow(light));
    shader.uniform1i(LLShaderMgr::PROJECTOR_SHADOW_INDEX, has_tile ? 0 : -1);
    shader.uniform1f(LLShaderMgr::PROJECTOR_SHADOW_FADE, 0.f); // the Legacy slots' fade; the pool's tiles do not fade in (D21)
    if (!has_tile)
    {
        return;
    }
    // the lookup matrix is the one of the pose the tile was drawn with (a lamp that moved since keeps a coherent shadow
    // until its tile is drawn again), taken into this frame's eye space: tile-local [0,1], so the shader's filter needs no
    // atlas term
    SpotGeom g;
    g.origin = gAgent.getPosAgentFromGlobal(ref->drawn.originGlobal);
    g.rot = ref->drawn.rot;
    g.scale = ref->drawn.scale;
    g.fov = ref->drawn.fov;
    g.radius = ref->drawn.radius;
    g.dist = ref->drawn.dist;
    g.isPoint = ref->drawn.isPoint;
    const LLMatrix4 lamp(g.rot, LLVector4(g.origin, 1.f));
    const F32 far_clip = g.dist + g.radius * 1.5f;
    const CellGrid& grid = ref->grid;
    const auto projection = grid.cells() ? glm::mat4(1.f) : spot_projection(g, far_clip);
    const auto lookup = llshadowview::forTile(get_current_modelview(), glm::make_mat4(&lamp.mMatrix[0][0]),
                                              grid.cells() ? nullptr : &projection, gGLManager.mGLVersion >= 4.6f);
    shader.uniformMatrix4fv(LLShaderMgr::PROJ_SHADOW_MATRIX, 1, GL_FALSE, glm::value_ptr(lookup.fromEye));
    auto& probe = render_extract::avatar;
    if (probe.reading)
    {
        for (int i = 0; i < probe.count; ++i)
        {
            auto& t = probe.tests[i];
            if (t.drawable != light || t.face >= kMaxCells) continue;
            const auto* r = grid.cells() ? cell_rec[t.face] : ref;
            t.consumed = r && r->lamp == t.lamp && !poseChanged(ref->drawnPose, r->drawnPose);
        }
    }
    const bool has_trans = (mTransAtlasL != 0);
    const F32 inv_extent = 1.f / F32(mPages ? mPages->side : mAtlasSize);
    if (!grid.cells())
    {
        const U32 width = producer.width(*ref);
        shader.uniform4f(LLShaderMgr::PROJ_SHADOW_TILE, (F32)ref->rect.x, (F32)ref->rect.y, (F32)width, inv_extent);
        shader.uniform4f(LLShaderMgr::PROJ_SHADOW_GRID, 1.f, 1.f, 0.f, has_trans ? 1.f : 0.f);
        render_extract::tile(false, ref->lamp, 0, ref->rect.x, ref->rect.y, width,
                             ref->drawnFrame, ref->layerFrame, g.fov, g.scale.mV[VX], g.scale.mV[VY]);
    }
    else
    {
        // Cube-face mode for wide projectors (<=5 faces) and omnidirectional point lights (6 faces):
        // proj_shadow_matrix transforms eye space -> lamp local space (-Z forward),
        // proj_shadow_grid = (has_trans ? -2 : -1, near_clip, far_clip, guard), proj_shadow_cells[0..5] = faces (-Z,+X,-X,+Y,-Y,+Z).
        F32 cells[kMaxCells * 4] = {};
        const U32 face_limit = g.isPoint ? 6u : 5u;
        for (U32 face = 0; face < face_limit; ++face)
        {
            const Record* r = cell_rec[face];
            if (r && !poseChanged(ref->drawnPose, r->drawnPose))
            {
                const U32 width = producer.width(*r);
                cells[face * 4 + 0] = (F32)r->rect.x;
                cells[face * 4 + 1] = (F32)r->rect.y;
                cells[face * 4 + 2] = (F32)width;
                cells[face * 4 + 3] = (F32)cellInterior(width, grid.guard());
                render_extract::tile(g.isPoint, r->lamp, face, r->rect.x, r->rect.y, width,
                                     r->drawnFrame, r->layerFrame, g.fov, g.scale.mV[VX], g.scale.mV[VY]);
            }
            else if (g.isPoint)
            {
                LL_WARNS_ONCE("ProjectorShadows") << "Incomplete point shadow cube, "
                                                  << (r ? "incompatible pose" : "missing face") << LL_ENDL;
            }
        }
        shader.uniform4f(LLShaderMgr::PROJ_SHADOW_TILE, 0.f, 0.f, 0.f, inv_extent);
        shader.uniform4f(LLShaderMgr::PROJ_SHADOW_GRID, has_trans ? -2.f : -1.f, cube_near_clip(g), far_clip, (F32)grid.guard());
        shader.uniform4fv(LLShaderMgr::PROJ_SHADOW_CELLS, kMaxCells, cells);
    }
    // the emitter's size for the penumbra
    const F32 emitter = emitterExtent(LLPipeline::RenderShadowLightSize);
    shader.uniform2f(LLShaderMgr::PROJ_SHADOW_LIGHT_SIZE, emitter, emitter);
    // the emitter's place: the projection centre of the same drawn pose as the matrix (not the lamp's live pose), in eye space
    const auto& origin_eye = lookup.originEye;
    shader.uniform3f(LLShaderMgr::PROJ_SHADOW_ORIGIN, origin_eye.x, origin_eye.y, origin_eye.z);
    if (producer.proxy)
    {
        // Publish from the same lamp pose that produced the fixed lookup.
        // Its scratch map lives for exactly the next deferred light draw.
        llproxy::View views[6]{};
        U32 mask=0;
        const U32 count=grid.cells() ? (g.isPoint ? 6u : 5u) : 1u;
        for (U32 i=0;i<count;i++)
        {
            auto& v=views[i];
            v.origin=g.origin;
            v.nearZ=grid.cells() ? cube_near_clip(g) : g.dist+.01f;
            v.farZ=far_clip;
            v.tanY=grid.cells() ? 1.f : std::tan(.5f*g.fov);
            v.tanX=grid.cells() ? 1.f : v.tanY*g.scale[VX]/g.scale[VY];
            cube_face_basis(i,v.right,v.up,v.front);
            v.right*=g.rot;
            v.up*=g.rot;
            v.front*=g.rot;
            if (!grid.cells() || (cell_rec[i] && !poseChanged(ref->drawnPose,cell_rec[i]->drawnPose)))
                mask|=1u<<i;
        }
        llproxy::pass.publish(shader.mProgramObject,views,mask);
    }
    if (ground && g.isPoint && mPages && mAtlasS && has_trans && mTransAtlasS)
    {
        if (llcomposite::cubeGate(cell_rec,*ref,composite.frame)!=llcomposite::Gate::Ready) return;
        if (!composite.selected && !composite.bind(mAtlasS,mTransAtlasS)) return;
        const auto intersects_lamp=[&](const Aabb& b) { return llcomposite::touches(cell_rec,b); };
        const auto diff=g.origin-LLViewerCamera::getInstance()->getOrigin();
        const bool inside=std::max({std::abs(diff[0]),std::abs(diff[1]),std::abs(diff[2])})<=far_clip+.2f;
        composite.publish(g.origin,far_clip,intersects_lamp,inside);
    }
}

bool LLProjectorShadows::hasPointShadow(const LLDrawable* light) const
{
    if (!active() || !light)
    {
        return false;
    }
    auto key = mKeyOf.find(light);
    if (key == mKeyOf.end())
    {
        return false;
    }
    if (llshadowadmission::policy(gGLManager.mGLVersion).currentPose)
        return llpointgrid::completeCube(mRecords.lower_bound(key->second << 4),mRecords.end(),key->second);
    for (auto it = mRecords.lower_bound(key->second << 4); it != mRecords.end() && (it->first >> 4) == key->second; ++it)
    {
        if (it->second.drawn.isPoint && llpointgrid::ready(it->second))
        {
            return true;
        }
    }
    return false;
}

void LLProjectorShadows::bindAtlas(LLGLSLShader& shader)
{
    if (!active())
    {
        return;
    }
    const S32 channel = shader.enableTexture(LLShaderMgr::PROJ_SHADOW_ATLAS, LLTexUnit::TT_TEXTURE);
    if (channel > -1)
    {
        gGL.getTexUnit(channel)->bindManual(LLTexUnit::TT_TEXTURE, mAtlasL);
    }
    if (mTransAtlasL)
    {
        const S32 tchan = shader.enableTexture(LLShaderMgr::PROJ_SHADOW_TRANS_ATLAS, LLTexUnit::TT_TEXTURE);
        if (tchan > -1)
        {
            gGL.getTexUnit(tchan)->bindManual(LLTexUnit::TT_TEXTURE, mTransAtlasL);
        }
    }
}

LLProjectorShadows::Stats LLProjectorShadows::getStats() const
{
    Stats st;
    st.present = active();
    st.level = mLevel.level();
    st.atlasSize = mPages ? mPages->side : mAtlasSize;
    st.lights = (U32)mKeyOf.size();
    st.cells = (U32)mRecords.size();
    st.resizes = mResizes;
    st.resizeRepacks = mResizeRepacks;
    st.resizeDeferred = mResizeDeferred;
    st.lightsWithoutTile = mLightsWithoutTile;
    st.tileRenders = mTileRenders;
    st.repacks = mRepacks;
    st.costEmaMs = mCostEmaMs;
    st.lastFrameRenderMs = mLastFrameRenderMs;
    st.lastFrameRenders = mLastFrameRenders;
    st.staticRenders = mStaticRenders;
    st.dynamicRenders = mDynamicRenders;
    st.lastFrameStatic = mLastFrameStatic;
    st.lastFrameDynamic = mLastFrameDynamic;
    st.layerRenders = mLayerRenders;
    st.lastFrameLayer = mLastFrameLayer;
    st.lastFrameAvatarDraws = mLastFrameAvatarDraws;
    st.pinnedObjects = (U32)mPins.pinnedObjects();
    st.moverObjects = LLShadowDirtyFeed::moverObjects();
    for (const Id128& id : mPins.pinnedIds())
    {
        LLUUID uuid;
        memcpy(uuid.mData, &id, sizeof(id));
        if (LLViewerObject* object = gObjectList.findObject(uuid))
        {
            st.pinnedTriangles += object->getTriangleCount();
        }
    }
    st.pendingTiles = mPendingTiles;
    st.avatarTiles = mAvatarTiles;
    st.dirtyBoxesLastFrame = mDirtyBoxes;
    st.causes = mCauses;
    st.frame = LLFrameTimer::getFrameCount();
    st.dirtyAgeMsMax = mDirtyAgeMsMax;
    st.dirtyRenders = mDirtyRenders;
    const U32 frame = LLFrameTimer::getFrameCount();
    for (const auto& entry : mRecords)
    {
        const Record& rec = entry.second;
        // the oldest PENDING tile: frames since the first change that touched it (0 in a static scene; a tile that is merely not
        // redrawn is not stale)
        if (rec.placed && rec.drawnFrame != 0 && rec.pending && rec.dirtyFrame != 0 && frame >= rec.dirtyFrame)
        {
            st.maxStaleFrames = std::max(st.maxStaleFrames, frame - rec.dirtyFrame);
        }
    }
    return st;
}

std::vector<LLProjectorShadows::TileInfo> LLProjectorShadows::getTiles() const
{
    std::vector<TileInfo> tiles;
    tiles.reserve(mRecords.size());
    for (const auto& entry : mRecords)
    {
        const Record& rec = entry.second;
        TileInfo t;
        t.key = rec.key;
        t.lamp = rec.lamp;
        t.cell = rec.cell;
        t.x = rec.rect.x;
        t.y = rec.rect.y;
        t.size = rec.placed ? rec.rect.size : 0;
        t.drawnFrame = rec.drawnFrame;
        t.camDist = rec.camDist;
        t.pending = rec.pending;
        t.avatar = rec.holdsAvatar || rec.avatarInLayer;
        t.poseStale = rec.poseStale;
        t.lampMoving = rec.lampMoving;
        tiles.push_back(t);
    }
    return tiles;
}
