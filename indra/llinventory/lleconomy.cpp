/**
 * @file lleconomy.cpp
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

#include "lleconomy.h"
#include "llerror.h"
#include "message.h"

// static
void LLGlobalEconomy::processEconomyData(LLMessageSystem* msg, LLGlobalEconomy* econ_data)
{
    S32 price_upload = -1;
    msg->getS32Fast(_PREHASH_Info, _PREHASH_PriceUpload, price_upload);
    econ_data->mPriceUpload = price_upload;

#if LL_LINUX
    // We can optionally fake the received upload price for testing.
    // Note that the server is within its rights to not obey our fake
    // price. :)
    const char* fakeprice_str = getenv("LL_FAKE_UPLOAD_PRICE");
    if (fakeprice_str)
    {
        S32 fakeprice = (S32)atoi(fakeprice_str);
        LL_WARNS() << "LL_FAKE_UPLOAD_PRICE: Faking upload price as L$" << fakeprice << LL_ENDL;
        econ_data->mPriceUpload = fakeprice;
    }
#endif
}
