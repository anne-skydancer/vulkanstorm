// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file llskinpalettessbo.cpp
 * @brief Triple-buffered persistent-mapped SSBO for rigged mesh skinning palettes.
 */

#include "llviewerprecompiledheaders.h"

#include "llskinpalettessbo.h"
#include "llglslshader.h"
#include "render_extract/m5_stall.h"

#include <cstring>

GLuint LLSkinPaletteSSBO::sBuffer     = 0;
F32*   LLSkinPaletteSSBO::sMapped     = nullptr;
GLsync LLSkinPaletteSSBO::sFences[LLSkinPaletteSSBO::NUM_SLICES] = { nullptr, nullptr, nullptr };
U32    LLSkinPaletteSSBO::sCurSlice   = 0;
U32    LLSkinPaletteSSBO::sCursorVec4 = 0;
U64    LLSkinPaletteSSBO::sEpoch      = 1;
bool   LLSkinPaletteSSBO::sSliceReady = false;
bool   LLSkinPaletteSSBO::sInitFailed = false;

bool LLSkinPaletteSSBO::initGL()
{
    if (sBuffer != 0)
    {
        return true;
    }
    if (sInitFailed)
    {
        return false;
    }

    if (gGLManager.mGLVersion < 4.5f
#if LL_WINDOWS
        || !glCreateBuffers || !glNamedBufferStorage || !glMapNamedBufferRange
        || !glUnmapNamedBuffer || !glBindBufferBase || !glFenceSync
        || !glClientWaitSync || !glDeleteSync
#endif
        )
    {
        LL_WARNS_ONCE("Shader") << "SkinPalette SSBO unavailable: GL 4.5+ buffer/sync entry points missing; using uniform fallback" << LL_ENDL;
        sInitFailed = true;
        return false;
    }

    GLuint buf = 0;
    glCreateBuffers(1, &buf);
    if (buf == 0)
    {
        LL_WARNS_ONCE("Shader") << "SkinPalette SSBO: glCreateBuffers failed; using uniform fallback" << LL_ENDL;
        sInitFailed = true;
        return false;
    }

    constexpr GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glNamedBufferStorage(buf, TOTAL_BYTES, nullptr, flags);

    void* ptr = glMapNamedBufferRange(buf, 0, TOTAL_BYTES, flags);
    if (!ptr)
    {
        LL_WARNS_ONCE("Shader") << "SkinPalette SSBO: glMapNamedBufferRange failed; using uniform fallback" << LL_ENDL;
        glDeleteBuffers(1, &buf);
        sInitFailed = true;
        return false;
    }

    sBuffer = buf;
    sMapped = static_cast<F32*>(ptr);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, LLGLSLShader::SSBO_SKIN_PALETTE, sBuffer);
    return true;
}

S32 LLSkinPaletteSSBO::upload(const LLVOAvatar::MatrixPaletteCache& mpc, U32 joint_count)
{
    if (joint_count == 0 || mpc.mGLMp.size() < static_cast<size_t>(joint_count) * 12)
    {
        return -1;
    }

    if (!initGL())
    {
        return -1;
    }

    if (!sSliceReady)
    {
        // Wait for the GPU to finish reading this ring slice from NUM_SLICES frames ago.
        if (sFences[sCurSlice] != nullptr)
        {
            constexpr GLuint64 WAIT_NS = 1000000000ULL; // 1 second per poll
            {
                render_extract::m5::StallScope guard(render_extract::m5::Phase::paletteWait);
                GLenum status = glClientWaitSync(sFences[sCurSlice], GL_SYNC_FLUSH_COMMANDS_BIT, WAIT_NS);
                while (status == GL_TIMEOUT_EXPIRED)
                {
                    status = glClientWaitSync(sFences[sCurSlice], 0, WAIT_NS);
                }
            }
            glDeleteSync(sFences[sCurSlice]);
            sFences[sCurSlice] = nullptr;
        }

        sCursorVec4 = 0;
        sSliceReady = true;
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, LLGLSLShader::SSBO_SKIN_PALETTE, sBuffer);
    }

    // Fast path: already uploaded this frame for this (avatar, skin).
    if (mpc.mSSBOEpoch == sEpoch && mpc.mSSBOOffset >= 0)
    {
        return mpc.mSSBOOffset;
    }

    const U32 num_vec4s = joint_count * 3;
    if (sCursorVec4 + num_vec4s > SLICE_VEC4S)
    {
        LL_WARNS_ONCE("Shader") << "SkinPalette SSBO slice full (" << SLICE_VEC4S
                                << " vec4s); falling back to uniform upload for remaining meshes this frame" << LL_ENDL;
        return -1;
    }

    const S32 offset = static_cast<S32>(sCurSlice * SLICE_VEC4S + sCursorVec4);
    std::memcpy(sMapped + static_cast<size_t>(offset) * 4,
                mpc.mGLMp.data(),
                static_cast<size_t>(num_vec4s) * 4 * sizeof(F32));

    sCursorVec4 += num_vec4s;
    mpc.mSSBOEpoch  = sEpoch;
    mpc.mSSBOOffset = offset;
    return offset;
}

void LLSkinPaletteSSBO::endFrame()
{
    if (sBuffer == 0 || !sSliceReady)
    {
        return;
    }

    if (sFences[sCurSlice] != nullptr)
    {
        glDeleteSync(sFences[sCurSlice]);
        sFences[sCurSlice] = nullptr;
    }

    sFences[sCurSlice] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    sCurSlice   = (sCurSlice + 1) % NUM_SLICES;
    sCursorVec4 = 0;
    sSliceReady = false;
    ++sEpoch;
}

void LLSkinPaletteSSBO::releaseGL()
{
    for (U32 i = 0; i < NUM_SLICES; ++i)
    {
        if (sFences[i] != nullptr)
        {
            glDeleteSync(sFences[i]);
            sFences[i] = nullptr;
        }
    }

    if (sBuffer != 0)
    {
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, LLGLSLShader::SSBO_SKIN_PALETTE, 0);
        if (sMapped != nullptr)
        {
            glUnmapNamedBuffer(sBuffer);
        }
        sMapped = nullptr;
        glDeleteBuffers(1, &sBuffer);
        sBuffer = 0;
    }

    sCurSlice   = 0;
    sCursorVec4 = 0;
    sSliceReady = false;
    sInitFailed = false;
    ++sEpoch;
}
