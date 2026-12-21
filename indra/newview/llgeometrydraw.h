// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llgeometrydevice.h"
#include "llspatialpartition.h"
#include "llvertexbuffer.h"

namespace llgeometry
{
inline Draw indexed(const LLDrawInfo& params) noexcept
{
    return {params.mVertexBuffer.get(), params.mStart, params.mEnd, params.mCount, params.mOffset};
}

// drawRange's assertions are compiled out of release builds. Check the
// local publication before either route, including a declined device draw.
inline bool validRange(const Draw& draw) noexcept
{
    return draw.buffer && draw.count && draw.count <= U32(S32_MAX) &&
        draw.start <= draw.end && draw.end < draw.buffer->getNumVerts() &&
        draw.offset < draw.buffer->getNumIndices() &&
        draw.count <= draw.buffer->getNumIndices() - draw.offset;
}

inline void drawIndexed(const Draw& draw, bool use_device)
{
    if (!validRange(draw) || (use_device && submit(draw)))
    {
        return;
    }

    draw.buffer->setBuffer();
    draw.buffer->drawRange(LLRender::TRIANGLES, draw.start, draw.end, draw.count, draw.offset);
}

inline void drawIndexed(const LLDrawInfo& params, bool use_device)
{
    drawIndexed(indexed(params), use_device);
}

// A caller that has bound the current palette can opt into rigged runs.
// Neither the owner nor the exact skin may change while that palette is
// borrowed. The caller checks pass-specific state before advancing.
struct NoRunSetup
{
    void operator()(U32) const noexcept {}
};

template<U32 limit = 64, bool allow_rigged = false, class Iterator, class Compatible, class Setup = NoRunSetup>
U32 drawAdjacent(Iterator first, Iterator end, Compatible compatible, Setup setup = {})
{
    static_assert(limit >= 2 && limit <= 64);
    const LLDrawInfo& head = **first;
    Draw draws[limit];
    draws[0] = indexed(head);
    U32 count = 1;
    const bool pose_ok = allow_rigged ? bool(head.mAvatar) == bool(head.mSkinInfo) :
                                       !head.mAvatar && !head.mSkinInfo;
    if (pose_ok && validRange(draws[0]) && draws[0].buffer->volume())
    {
        const auto source = draws[0].buffer->elementSource();
        for (auto next = first + 1; count < limit && next != end && *next; ++next)
        {
            const LLDrawInfo& item = **next;
            const Draw draw = indexed(item);
            if (!validRange(draw) || !draw.buffer->volume() ||
                head.mAvatar != item.mAvatar || head.mSkinInfo != item.mSkinInfo ||
                head.mModelMatrix != item.mModelMatrix ||
                draws[0].buffer->getTypeMask() != draw.buffer->getTypeMask())
            {
                break;
            }
            const auto other = draw.buffer->elementSource();
            if (source.vertices != other.vertices || source.indices != other.indices ||
                source.type != other.type || source.stride != other.stride || !compatible(head, item))
            {
                break;
            }
            draws[count++] = draw;
        }
    }

    // The alpha motion pass certifies this exact run, also when a
    // declined multi-draw replays it through individual commands.
    setup(count);
    if (count == 1 || !submitBatch(draws, count))
    {
        // A declined run issued nothing. Replay each member once with
        // the same bindings, without repeatedly rescanning the suffix.
        for (U32 i = 0; i < count; ++i)
        {
            drawIndexed(draws[i], true);
        }
    }
    return count;
}
}
