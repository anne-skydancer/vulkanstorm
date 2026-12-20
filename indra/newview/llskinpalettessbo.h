// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file llskinpalettessbo.h
 * @brief Triple-buffered persistent-mapped SSBO for rigged mesh skinning palettes.
 *
 * Replaces per-draw glUniformMatrix3x4fv(matrixPalette) uploads with a single
 * per-frame copy per unique (avatar, skin) into a persistent coherent SSBO,
 * referenced across G-buffer, shadow cascades, OIT, glow, and reflection probe
 * passes by a single integer uniform (skin_palette_offset).
 */

#ifndef LL_LLSKINPALETTESSBO_H
#define LL_LLSKINPALETTESSBO_H

#include "llgl.h"
#include "llvoavatar.h"

class LLSkinPaletteSSBO
{
public:
    // Upload (or return the already-uploaded offset for) a rigged mesh's skin
    // palette in the current frame's SSBO slice.
    // Returns a non-negative offset in vec4 units (3 vec4s per joint), or -1 if
    // the SSBO is busy, unavailable or full. The caller uploads the current
    // pose with uniformMatrix3x4fv in that case.
    static S32 upload(const LLVOAvatar::MatrixPaletteCache& mpc, U32 joint_count);

    // Place a GPU fence for the current frame's slice and advance to the next
    // ring slice. Call once per frame on the main GL thread just before swapBuffers().
    static void endFrame();

    // Delete fences and unmap/delete the GL buffer. Call on GL teardown or
    // buffer reset (LLPipeline::releaseGLBuffers()) on the main GL thread.
    static void releaseGL();

private:
    static bool initGL();

    static constexpr U32 NUM_SLICES  = 3;
    // 16 MB per slice = 1,048,576 vec4s = 349,525 joints (>3,177 full 110-joint meshes/frame).
    // 3 slices = 48 MB total. Max offset = 3,145,728 (< 2^24, exact in F32 uniform cache).
    static constexpr U32 SLICE_VEC4S = 1024 * 1024;
    static constexpr GLsizeiptr SLICE_BYTES = static_cast<GLsizeiptr>(SLICE_VEC4S) * 4 * sizeof(F32);
    static constexpr GLsizeiptr TOTAL_BYTES = SLICE_BYTES * NUM_SLICES;

    static GLuint sBuffer;
    static F32*   sMapped;
    static GLsync sFences[NUM_SLICES];
    static U32    sCurSlice;
    static U32    sCursorVec4;
    static U64    sEpoch;
    // Owned by the display context. Only a writable slice accepts a memcpy.
    enum class State { Unchecked, Writable, BusyUntilSwap, DisabledUntilRelease };
    static State sState;
};

#endif // LL_LLSKINPALETTESSBO_H
