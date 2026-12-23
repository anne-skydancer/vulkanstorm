// SPDX-License-Identifier: GPL-3.0-or-later
// Vulkanstorm Viewer Source Code
// Copyright (C) 2026, Anne Skydancer

#include "llviewerprecompiledheaders.h"
#include "llgeometryplatform.h"
#if LL_HAS_GL46_DEVICE
#include "llslangcluster.h"
#include "llgl46entry.h"

#include "llcamera.h"
#include "lldir.h"
#include "llglslshader.h"
#include "llrender.h"
#include "llrendertarget.h"
#include "llvertexbuffer.h"

#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>
#include <glm/gtc/type_ptr.hpp>

namespace
{

constexpr GLsizeiptr kGridBytes = sizeof(vkstorm::slang::ClusterCell) * vkstorm::slang::kClusterCount;
constexpr GLsizeiptr kIdxBytes  = sizeof(U32) * vkstorm::slang::kClusterCount * vkstorm::slang::kMaxLightsPerCluster;
constexpr GLsizeiptr kLightBytes = sizeof(vkstorm::slang::GpuLight) * LLClusteredLighting::kBatchLimit;

// Slot zero also carries the reflection probe block. Save the indexed
// ranges and the generic bindings separately, including zero-sized base
// bindings. The display thread owns the entire scope.
class ClusterBindings final
{
    struct Range
    {
        GLint name{};
        GLint64 start{}, size{};
    };
    Range saved[4];
    GLint uniform{}, storage{};
public:
    ClusterBindings()
    {
        glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &uniform);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &storage);
        for (GLuint i = 0; i < 4; ++i)
        {
            auto& r = saved[i];
            glGetIntegeri_v(i ? GL_SHADER_STORAGE_BUFFER_BINDING : GL_UNIFORM_BUFFER_BINDING, i, &r.name);
            if (!r.name) continue;
            glGetInteger64i_v(i ? GL_SHADER_STORAGE_BUFFER_START : GL_UNIFORM_BUFFER_START, i, &r.start);
            glGetInteger64i_v(i ? GL_SHADER_STORAGE_BUFFER_SIZE : GL_UNIFORM_BUFFER_SIZE, i, &r.size);
        }
    }

    ~ClusterBindings()
    {
        for (GLuint i = 0; i < 4; ++i)
        {
            const auto& r = saved[i];
            const GLenum target = i ? GL_SHADER_STORAGE_BUFFER : GL_UNIFORM_BUFFER;
            if (r.name && r.size)
                glBindBufferRange(target, i, GLuint(r.name), GLintptr(r.start), GLsizeiptr(r.size));
            else
                glBindBufferBase(target, i, GLuint(r.name));
        }
        glBindBuffer(GL_UNIFORM_BUFFER, GLuint(uniform));
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, GLuint(storage));
    }
};

bool read_slang_glsl(const std::string& filename, std::string& out_source)
{
    const std::string path = gDirUtilp->getExpandedFilename(LL_PATH_APP_SETTINGS, "shaders", "class1", filename);
    std::ifstream ifs(path, std::ios::in | std::ios::binary);
    if (!ifs.is_open())
    {
        LL_WARNS("Shader") << "LLClusteredLighting: could not open Slang-generated shader: " << path << LL_ENDL;
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    out_source = ss.str();
    return !out_source.empty();
}

GLuint compile_standalone_stage(GLenum stage, const std::string& filename)
{
    std::string src;
    if (!read_slang_glsl(filename, src))
    {
        return 0;
    }
    GLuint sh = glCreateShader(stage);
    const char* ptr = src.c_str();
    const GLint len = (GLint)src.size();
    glShaderSource(sh, 1, &ptr, &len);
    glCompileShader(sh);

    GLint ok = GL_FALSE;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        GLint log_len = 0;
        glGetShaderiv(sh, GL_INFO_LOG_LENGTH, &log_len);
        std::string log(log_len > 0 ? log_len : 1, '\0');
        if (log_len > 0)
        {
            glGetShaderInfoLog(sh, log_len, nullptr, log.data());
        }
        LL_WARNS("Shader") << "LLClusteredLighting: failed to compile " << filename << ":\n" << log << LL_ENDL;
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

GLuint link_program(GLuint s0, GLuint s1, const char* label)
{
    GLuint prog = glCreateProgram();
    if (s0) glAttachShader(prog, s0);
    if (s1) glAttachShader(prog, s1);
    glLinkProgram(prog);

    GLint ok = GL_FALSE;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        GLint log_len = 0;
        glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &log_len);
        std::string log(log_len > 0 ? log_len : 1, '\0');
        if (log_len > 0)
        {
            glGetProgramInfoLog(prog, log_len, nullptr, log.data());
        }
        LL_WARNS("Shader") << "LLClusteredLighting: failed to link " << label << ":\n" << log << LL_ENDL;
        glDeleteProgram(prog);
        prog = 0;
    }
    if (s0) glDeleteShader(s0);
    if (s1) glDeleteShader(s1);
    return prog;
}

} // namespace

LLClusteredLighting::~LLClusteredLighting()
{
    // GL resources must be freed while the context is still alive via release().
    llassert(!mReady && mClusterProg == 0 && mLightingProg == 0);
}

bool LLClusteredLighting::init()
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
    const auto failed = [this]()
    {
        release();
        mAttempted = true; // Retry only after explicit release on reload or teardown.
        return false;
    };

    // Test the GL version, not function pointers: on Linux GL 4.6 symbols are linked directly
    // and testing their address against null fails -Werror=address.
    if (gGLManager.mGLVersion < 4.59f)
    {
        LL_INFOS("Shader") << "LLClusteredLighting: requires OpenGL 4.6 Core (compute + persistent storage); using legacy point-light path." << LL_ENDL;
        return false;
    }
    if (!LL_GL46_ENTRY(glCreateBuffers) || !LL_GL46_ENTRY(glNamedBufferStorage) ||
        !LL_GL46_ENTRY(glMapNamedBufferRange) || !LL_GL46_ENTRY(glGetNamedBufferParameteri64v) ||
        !LL_GL46_ENTRY(glCreateVertexArrays) || !LL_GL46_ENTRY(glBindBufferRange) ||
        !LL_GL46_ENTRY(glDispatchCompute) || !LL_GL46_ENTRY(glMemoryBarrier) ||
        !LL_GL46_ENTRY(glBindBufferBase) || !LL_GL46_ENTRY(glGetIntegeri_v) || !LL_GL46_ENTRY(glGetInteger64i_v) ||
        !LL_GL46_ENTRY(glClientWaitSync) || !LL_GL46_ENTRY(glFenceSync) || !LL_GL46_ENTRY(glDeleteSync))
    {
        LL_WARNS_ONCE("Shader") << "Cluster storage, dispatch or sync entry point missing, using direct lights" << LL_ENDL;
        return false;
    }

    GLuint cs = compile_standalone_stage(GL_COMPUTE_SHADER, "slang/cluster/lightClusterC.glsl");
    if (!cs)
    {
        return false;
    }
    mClusterProg = link_program(cs, 0, "lightClusterC");
    if (!mClusterProg)
    {
        return failed();
    }

    GLuint vs = compile_standalone_stage(GL_VERTEX_SHADER, "slang/cluster/fullscreenTriV.glsl");
    GLuint fs = compile_standalone_stage(GL_FRAGMENT_SHADER, "slang/cluster/clusteredPointLightF.glsl");
    if (!vs || !fs)
    {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return failed();
    }
    mLightingProg = link_program(vs, fs, "clusteredPointLight");
    if (!mLightingProg)
    {
        return failed();
    }

    constexpr GLbitfield kPersistFlags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    GLint ubo_align = 256;
    GLint ssbo_align = 256;
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &ubo_align);
    glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &ssbo_align);
    const GLsizeiptr ubo_a  = (GLsizeiptr)llmax(ubo_align, 256);
    const GLsizeiptr ssbo_a = (GLsizeiptr)llmax(ssbo_align, 256);
    auto align_up = [](GLsizeiptr v, GLsizeiptr a) -> GLsizeiptr { return (v + a - 1) & ~(a - 1); };

    mPerViewStride   = align_up((GLsizeiptr)sizeof(vkstorm::slang::PerViewUBO), ubo_a);
    mLightListStride = align_up(kLightBytes, ssbo_a);
    // The next compute dispatch must not overwrite a grid still being
    // read by the preceding fullscreen pass. Fence all four ranges together.
    mGridStride      = align_up(kGridBytes, ssbo_a);
    mIndexStride     = align_up(kIdxBytes, ssbo_a);

    // Validate the compute outputs as well as the two upload mappings before
    // admitting a light. Named allocation leaves the caller's bindings alone.
    const auto allocate = [](GLuint& name, GLsizeiptr stride, GLbitfield flags)
    {
        glCreateBuffers(1, &name);
        if (!name) return false;
        const auto bytes = stride * kRingFrames;
        glNamedBufferStorage(name, bytes, nullptr, flags);
        GLint64 actual = 0;
        glGetNamedBufferParameteri64v(name, GL_BUFFER_SIZE, &actual);
        return actual == bytes;
    };
    glCreateVertexArrays(1, &mEmptyVAO);
    if (!mEmptyVAO || !allocate(mPerViewUBO, mPerViewStride, kPersistFlags)
        || !allocate(mLightListSSBO, mLightListStride, kPersistFlags)
        || !allocate(mClusterGridSSBO, mGridStride, 0)
        || !allocate(mClusterIdxSSBO, mIndexStride, 0))
    {
        LL_WARNS_ONCE("Shader") << "Cluster storage allocation failed, using direct lights" << LL_ENDL;
        return failed();
    }
    mPerViewMapped = static_cast<U8*>(glMapNamedBufferRange(mPerViewUBO, 0, mPerViewStride * kRingFrames, kPersistFlags));
    mLightListMapped = static_cast<U8*>(glMapNamedBufferRange(mLightListSSBO, 0, mLightListStride * kRingFrames, kPersistFlags));
    if (!mPerViewMapped || !mLightListMapped)
    {
        LL_WARNS("Shader") << "LLClusteredLighting: persistent buffer mapping failed; falling back to legacy point-light path." << LL_ENDL;
        return failed();
    }

    mReady = true;
    LL_INFOS("Shader") << "LLClusteredLighting: initialized Slang->GLSL 460 clustered point-light pipeline (16x9x24 clusters, max "
                       << kBatchLimit << " clustered lights per view, direct overflow)." << LL_ENDL;
    return true;
}

void LLClusteredLighting::release()
{
    for (U32 i = 0; i < kRingFrames; ++i)
    {
        if (mFences[i])
        {
            glDeleteSync(mFences[i]);
            mFences[i] = nullptr;
        }
    }
    if (mPerViewUBO)
    {
        glDeleteBuffers(1, &mPerViewUBO);
        mPerViewUBO = 0;
        mPerViewMapped = nullptr;
    }
    if (mLightListSSBO)
    {
        glDeleteBuffers(1, &mLightListSSBO);
        mLightListSSBO = 0;
        mLightListMapped = nullptr;
    }
    if (mClusterGridSSBO)
    {
        glDeleteBuffers(1, &mClusterGridSSBO);
        mClusterGridSSBO = 0;
    }
    if (mClusterIdxSSBO)
    {
        glDeleteBuffers(1, &mClusterIdxSSBO);
        mClusterIdxSSBO = 0;
    }
    if (mClusterProg)
    {
        glDeleteProgram(mClusterProg);
        mClusterProg = 0;
    }
    if (mLightingProg)
    {
        glDeleteProgram(mLightingProg);
        mLightingProg = 0;
    }
    if (mEmptyVAO)
    {
        glDeleteVertexArrays(1, &mEmptyVAO);
        mEmptyVAO = 0;
    }
    mPerViewStride = 0;
    mLightListStride = 0;
    mGridStride = 0;
    mIndexStride = 0;
    mReady = false;
    mAttempted = false;
    mRingSlot = 0;
    mFrameIndex = 0;
}

bool LLClusteredLighting::tryAcquire()
{
    if (!mReady) return false;
    GLsync& fence = mFences[mRingSlot];
    if (!fence) return true;

    const GLenum status = glClientWaitSync(fence, 0, 0);
    if (status == GL_TIMEOUT_EXPIRED) return false;
    if (status != GL_ALREADY_SIGNALED && status != GL_CONDITION_SATISFIED)
    {
        LL_WARNS_ONCE("Shader") << "Cluster fence poll failed, using direct lights until release" << LL_ENDL;
        mReady = false;
        return false;
    }
    glDeleteSync(fence);
    fence = nullptr;
    return true;
}

void LLClusteredLighting::dispatchAndRender(const LLCamera& camera,
                                            const std::vector<vkstorm::slang::GpuLight>& lights,
                                            bool classic_mode,
                                            LLRenderTarget* gbuf,
                                            U32 light_func_tex)
{
    if (lights.empty()) return;
    if (!mReady || !gbuf || mFences[mRingSlot] || lights.size() > kBatchLimit)
    {
        llassert(false); // Caller must choose direct illumination before collecting lights.
        return;
    }

    LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE;
    LL_PROFILE_GPU_ZONE("clustered point lights (Slang)");

    const U32 slot = mRingSlot;
    const U32 count = static_cast<U32>(lights.size());
    const F32 near_z = llmax(camera.getNear(), 0.05f);
    const F32 far_z  = llmax(camera.getFar(), near_z + 1.f);

    const glm::mat4 view_mat = get_current_modelview();
    const glm::mat4 proj_mat = get_current_projection();
    const glm::mat4 inv_proj = glm::inverse(proj_mat);
    const glm::mat4 inv_view = glm::inverse(view_mat);

    vkstorm::slang::PerViewUBO ubo{};
    std::memcpy(ubo.viewMatrix, glm::value_ptr(view_mat), sizeof(ubo.viewMatrix));
    std::memcpy(ubo.projMatrix, glm::value_ptr(proj_mat), sizeof(ubo.projMatrix));
    std::memcpy(ubo.invProjMatrix, glm::value_ptr(inv_proj), sizeof(ubo.invProjMatrix));
    std::memcpy(ubo.viewToWorld, glm::value_ptr(inv_view), sizeof(ubo.viewToWorld));

    const LLVector3 origin = camera.getOrigin();
    ubo.cameraPos[0] = origin.mV[VX];
    ubo.cameraPos[1] = origin.mV[VY];
    ubo.cameraPos[2] = origin.mV[VZ];
    ubo.cameraPos[3] = near_z;

    const F32 vp_w = (F32)llmax(gGLViewport[2], 1);
    const F32 vp_h = (F32)llmax(gGLViewport[3], 1);
    ubo.viewport[0] = vp_w;
    ubo.viewport[1] = vp_h;
    ubo.viewport[2] = 1.f / vp_w;
    ubo.viewport[3] = 1.f / vp_h;

    ubo.clusterParams[0] = near_z;
    ubo.clusterParams[1] = far_z;
    ubo.clusterParams[2] = std::log(far_z / near_z);
    ubo.clusterParams[3] = (F32)vkstorm::slang::kClusterSlicesZ;

    ubo.lightCount = count;
    ubo.frameIndex = mFrameIndex++;
    ubo.flags      = classic_mode ? 1u : 0u;

    std::memcpy(mPerViewMapped + slot * mPerViewStride, &ubo, sizeof(ubo));
    std::memcpy(mLightListMapped + slot * mLightListStride, lights.data(), sizeof(vkstorm::slang::GpuLight) * count);

    const ClusterBindings bindings;
    glBindBufferRange(GL_UNIFORM_BUFFER, vkstorm::slang::kBindingPerViewUBO, mPerViewUBO, slot * mPerViewStride, (GLsizeiptr)sizeof(vkstorm::slang::PerViewUBO));
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, vkstorm::slang::kBindingLightListSSBO, mLightListSSBO, slot * mLightListStride, kLightBytes);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, vkstorm::slang::kBindingClusterGridSSBO, mClusterGridSSBO, slot * mGridStride, kGridBytes);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, vkstorm::slang::kBindingClusterIndexSSBO, mClusterIdxSSBO, slot * mIndexStride, kIdxBytes);

    // 1. Compute pass: bin all active lights into 16x9x24 view-frustum clusters (workgroup 8x4x2 -> dispatch 2x3x12)
    LLGLSLShader::unbind();
    glUseProgram(mClusterProg);
    glDispatchCompute(vkstorm::slang::kClusterTilesX / 8,
                      (vkstorm::slang::kClusterTilesY + 3) / 4,
                      vkstorm::slang::kClusterSlicesZ / 2);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // 2. Single fullscreen-triangle pass shading all clustered point lights (additive blend already active)
    gGL.getTexUnit(8)->bind(gbuf, true);
    gbuf->bindTexture(0, 9, LLTexUnit::TFO_POINT);
    gbuf->bindTexture(2, 10, LLTexUnit::TFO_POINT);
    gbuf->bindTexture(1, 11, LLTexUnit::TFO_POINT);
    gGL.getTexUnit(12)->bindManual(LLTexUnit::TT_TEXTURE, light_func_tex);

    {
        LLGLDepthTest no_depth(GL_FALSE);
        GLint prev_vao = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
        glUseProgram(mLightingProg);
        glBindVertexArray(mEmptyVAO);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(static_cast<GLuint>(prev_vao));
    }

    glUseProgram(0);
    LLGLSLShader::sCurBoundShaderPtr = nullptr;

    for (S32 u = 8; u <= 12; ++u)
    {
        gGL.getTexUnit(u)->unbind(LLTexUnit::TT_TEXTURE);
    }

    mFences[slot] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!mFences[slot])
    {
        // This draw already contributed. Replaying it now would double the
        // light, and recycling this slot later would race unfenced reads.
        LL_WARNS_ONCE("Shader") << "Cluster fence creation failed, using direct lights until release" << LL_ENDL;
        mReady = false;
        return;
    }
    mRingSlot = (slot + 1) % kRingFrames;
}

#endif
