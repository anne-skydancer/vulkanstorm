/**
 * @file lllandmark.cpp
 * @brief Landmark asset class
 *
 * $LicenseInfo:firstyear=2002&license=viewerlgpl$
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
#include "lllandmark.h"

#include <algorithm>
#include <iterator>
#include <string_view>

#include "lllegacyparse.h"
#include "message.h"
#include "llregionhandle.h"

namespace
{
    // sscanf("<key> %f %f %f"): the key at the start of text, then three finite numbers. out is left unchanged on
    // failure.
    template <typename T>
    bool read_position(std::string_view text, std::string_view key, T (&out)[3])
    {
        if (!text.starts_with(key))
        {
            return false;
        }
        text.remove_prefix(key.size());
        T values[3];
        for (T& value : values)
        {
            if (!LLLegacyParse::read_finite(text, value))
            {
                return false;
            }
        }
        std::copy(std::begin(values), std::end(values), std::begin(out));
        return true;
    }
}

LLLandmark::region_map_t LLLandmark::mRegions;
LLLandmark::region_callback_map_t LLLandmark::sRegionCallbackMap;

LLLandmark::LLLandmark() :
    mGlobalPositionKnown(false)
{
}

LLLandmark::LLLandmark(const LLVector3d& pos) :
    mGlobalPositionKnown(true),
    mGlobalPos( pos )
{
}

bool LLLandmark::getGlobalPos(LLVector3d& pos)
{
    if(mGlobalPositionKnown)
    {
        pos = mGlobalPos;
    }
    else if(mRegionID.notNull())
    {
        U32 g_x = 0;
        U32 g_y = 0;
        region_map_t::iterator it = mRegions.find(mRegionID);
        if(it != mRegions.end())
        {
            from_region_handle((*it).second.mRegionHandle, &g_x, &g_y);
        }
        if((g_x > 0) && (g_y > 0))
        {
            // Summed in double: a float sum rounds the position, and a caller that
            // subtracts the local position to get the region origin then lands in
            // the neighbouring region.
            pos.mdV[0] = (F64)g_x + (F64)mRegionPos.mV[0];
            pos.mdV[1] = (F64)g_y + (F64)mRegionPos.mV[1];
            pos.mdV[2] = mRegionPos.mV[2];
            setGlobalPos(pos);
        }
    }
    return mGlobalPositionKnown;
}

void LLLandmark::setGlobalPos(const LLVector3d& pos)
{
    mGlobalPos = pos;
    mGlobalPositionKnown = true;
}

bool LLLandmark::getRegionID(LLUUID& region_id)
{
    if(mRegionID.notNull())
    {
        region_id = mRegionID;
        return true;
    }
    return false;
}

LLVector3 LLLandmark::getRegionPos() const
{
    return mRegionPos;
}


// static
LLLandmark* LLLandmark::constructFromString(const char *buffer, const S32 buffer_size)
{
    S32 chars_read = 0;
    S32 chars_read_total = 0;
    S32 count = 0;
    U32 version = 0;

    bool bad_block = false;
    LLLandmark* result = NULL;

    // read version: each space of "Landmark version %u\n" matched any run of white space,
    // including none; a version that does not fit is a bad block.
    {
        const std::string_view whole(buffer);
        std::string_view text = whole;
        bool header_ok = text.starts_with("Landmark");
        if (header_ok)
        {
            text = LLLegacyParse::skip_space(text.substr(8));
            header_ok = text.starts_with("version");
        }
        if (header_ok)
        {
            text.remove_prefix(7);
            header_ok = LLLegacyParse::read_u32(text, version);
        }
        if (header_ok)
        {
            text = LLLegacyParse::skip_space(text);
            chars_read_total = (S32)(whole.size() - text.size());
        }
        if (!header_ok
            || chars_read_total >= buffer_size)
        {
            bad_block = true;
        }
    }

    if (!bad_block)
    {
        switch (version)
        {
            case 1:
            {
                LLVector3d pos;
                // read position
                if (!read_position(buffer + chars_read_total, "position", pos.mdV))
                {
                    bad_block = true;
                }
                else
                {
                    LL_DEBUGS("Landmark") << "Landmark read: " << pos << LL_ENDL;
                    result = new LLLandmark(pos);
                }
                break;
            }
            case 2:
            {
                // *NOTE: Changing the buffer size will require changing the
                // scanf call below.
                char region_id_str[MAX_STRING] = {};
                LLVector3 pos;
                LLUUID region_id;
                count = sscanf( buffer + chars_read_total,
                                "region_id %254s\n%n",
                                region_id_str,
                                &chars_read);
                chars_read_total += chars_read;

                if (count != 1
                    || chars_read_total >= buffer_size
                    || !LLUUID::validate(region_id_str))
                {
                    bad_block = true;
                }

                if (!bad_block)
                {
                    region_id.set(region_id_str);
                    if (region_id.isNull())
                    {
                        bad_block = true;
                    }
                }

                if (!bad_block)
                {
                    if (!read_position(buffer + chars_read_total, "local_pos", pos.mV))
                    {
                        bad_block = true;
                    }
                    else
                    {
                        result = new LLLandmark;
                        result->mRegionID = region_id;
                        result->mRegionPos = pos;
                    }
                }
                break;
            }
            default:
            {
                LL_INFOS("Landmark") << "Encountered Unknown landmark version " << version << LL_ENDL;
                break;
            }
        }
    }

    if (bad_block)
    {
        LL_INFOS("Landmark") << "Bad Landmark Asset: bad _DATA_ block." << LL_ENDL;
    }
    return result;
}


// static
void LLLandmark::registerCallbacks(LLMessageSystem* msg)
{
    msg->setHandlerFunc("RegionIDAndHandleReply", &processRegionIDAndHandle);
}

// static
void LLLandmark::requestRegionHandle(
    LLMessageSystem* msg,
    const LLHost& upstream_host,
    const LLUUID& region_id,
    const region_handle_callback_t& callback)
{
    if(region_id.isNull())
    {
        // don't bother with checking - it's 0.
        LL_DEBUGS("Landmark") << "requestRegionHandle: null" << LL_ENDL;
        if(callback)
        {
            const U64 U64_ZERO = 0;
            callback(region_id, U64_ZERO);
        }
    }
    else
    {
        region_map_t::iterator it = mRegions.find(region_id);
        if(it == mRegions.end())
        {
            LL_DEBUGS("Landmark") << "requestRegionHandle: upstream" << LL_ENDL;
            if(callback)
            {
                sRegionCallbackMap.emplace(region_id, callback);
            }
            LL_DEBUGS("Landmark") << "Landmark requesting information about: "
                     << region_id << LL_ENDL;
            msg->newMessage("RegionHandleRequest");
            msg->nextBlock("RequestBlock");
            msg->addUUID("RegionID", region_id);
            msg->sendReliable(upstream_host);
        }
        else if(callback)
        {
            // we have the answer locally - just call the callack.
            LL_DEBUGS("Landmark") << "requestRegionHandle: ready" << LL_ENDL;
            // A copy: the callback may request another handle, which expires entries.
            const U64 region_handle = (*it).second.mRegionHandle;
            callback(region_id, region_handle);
        }
    }

    // As good a place as any to expire old entries.
    expireOldEntries();
}

// static
void LLLandmark::processRegionIDAndHandle(LLMessageSystem* msg, void**)
{
    LLUUID region_id;
    msg->getUUID("ReplyBlock", "RegionID", region_id);
    mRegions.erase(region_id);
    CacheInfo info;
    const F32 CACHE_EXPIRY_SECONDS = 60.0f * 10.0f; // ten minutes
    info.mTimer.setTimerExpirySec(CACHE_EXPIRY_SECONDS);
    msg->getU64("ReplyBlock", "RegionHandle", info.mRegionHandle);
    region_map_t::value_type vt(region_id, info);
    mRegions.insert(vt);

#if LL_DEBUG
    U32 grid_x, grid_y;
    grid_from_region_handle(info.mRegionHandle, &grid_x, &grid_y);
    LL_DEBUGS() << "Landmark got reply for region: " << region_id << " "
             << grid_x << "," << grid_y << LL_ENDL;
#endif

    // make all the callbacks here. Each is taken out of the map before it
    // runs, so a callback that requests another handle cannot disturb it.
    region_callback_map_t::iterator it;
    while((it = sRegionCallbackMap.find(region_id)) != sRegionCallbackMap.end())
    {
        region_handle_callback_t callback = std::move((*it).second);
        sRegionCallbackMap.erase(it);
        callback(region_id, info.mRegionHandle);
    }
}

// static
void LLLandmark::expireOldEntries()
{
    for(region_map_t::iterator it = mRegions.begin(); it != mRegions.end(); )
    {
        if((*it).second.mTimer.hasExpired())
        {
            mRegions.erase(it++);
        }
        else
        {
            ++it;
        }
    }
}
