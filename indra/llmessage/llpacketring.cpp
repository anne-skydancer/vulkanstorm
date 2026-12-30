/**
 * @file llpacketring.cpp
 * @brief implementation of LLPacketRing class.
 *
 * $LicenseInfo:firstyear=2001&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#include "linden_common.h"

#include "llpacketring.h"

#include "llerror.h"

constexpr size_t MAX_BUFFER_RING_SIZE = 8192;

// DANGER: don't adjust DEFAULT_BUFFER_RING_SIZE unless you know what
// you're doing.  Its value affects the "buffer load rate" which is used
// to supply backpressure to an overloaded nework queue.
constexpr size_t DEFAULT_BUFFER_RING_SIZE = 256;

LLPacketRing::LLPacketRing()
    : mRing(DEFAULT_BUFFER_RING_SIZE, nullptr)
{
    LLHost invalid_host;
    for (size_t i = 0; i < mRing.size(); ++i)
    {
        mRing[i] = new LLPacketBuffer(invalid_host, nullptr, 0);
    }
}

LLPacketRing::~LLPacketRing()
{
    for (auto* packet : mRing)
    {
        delete packet;
    }
    mRing.clear();
    mNumBufferedPackets = 0;
    mNumBufferedBytes = 0;
    mHeadIndex = 0;
}

bool LLPacketRing::pushPacket(const LLPacketBuffer& packet)
{
    if (static_cast<size_t>(mNumBufferedPackets) >= mRing.size() && !expandRing())
    {
        return false;
    }
    *mRing[mHeadIndex] = packet;
    mHeadIndex = static_cast<S16>((mHeadIndex + 1) % mRing.size());
    ++mNumBufferedPackets;
    mNumBufferedBytes += packet.getSize();
    return true;
}

bool LLPacketRing::popPacket(LLPacketBuffer& packet)
{
    if (mNumBufferedPackets <= 0)
    {
        return false;
    }

    const size_t ring_size = mRing.size();
    const size_t tail_index = (static_cast<size_t>(mHeadIndex) + ring_size -
                               static_cast<size_t>(mNumBufferedPackets)) % ring_size;

    LLPacketBuffer* slot = mRing[tail_index];
    S32 packet_size = slot->getSize();

    packet = *slot;

    --mNumBufferedPackets;
    mNumBufferedBytes -= packet_size;

    // <Vulkanstorm> A flood can grow the ring to 8192 slots of 8 KB. Once it has drained,
    // give the extra slots back (an empty ring holds no live data, so any slots can go).
    if (mNumBufferedPackets == 0 && mRing.size() > DEFAULT_BUFFER_RING_SIZE)
    {
        for (size_t i = DEFAULT_BUFFER_RING_SIZE; i < mRing.size(); ++i)
        {
            delete mRing[i];
        }
        mRing.resize(DEFAULT_BUFFER_RING_SIZE);
        mRing.shrink_to_fit();
        mHeadIndex = 0;
    }
    // </Vulkanstorm>

    llassert(mNumBufferedPackets > 0 || mNumBufferedBytes == 0);

    return true;
}

bool LLPacketRing::expandRing()
{
    constexpr size_t BUFFER_RING_EXPANSION = 512;
    const size_t old_size = mRing.size();
    const size_t new_size = llmin(old_size + BUFFER_RING_EXPANSION, MAX_BUFFER_RING_SIZE);
    if (new_size == old_size)
    {
        return false;
    }

    // Lay existing entries out linearly in FIFO order starting at index 0.
    std::vector<LLPacketBuffer*> new_ring(new_size, nullptr);
    for (size_t i = 0; i < old_size; ++i)
    {
        const size_t j = (static_cast<size_t>(mHeadIndex) + i) % old_size;
        new_ring[i] = mRing[j];
    }

    LLHost invalid_host;
    for (size_t i = old_size; i < new_size; ++i)
    {
        new_ring[i] = new LLPacketBuffer(invalid_host, nullptr, 0);
    }

    mRing.swap(new_ring);
    mHeadIndex = mNumBufferedPackets;
    return true;
}

F32 LLPacketRing::getBufferLoadRate() const
{
    return (F32)mNumBufferedPackets / (F32)DEFAULT_BUFFER_RING_SIZE;
}
