/**
 * @file lleconomy.h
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

#ifndef LL_LLECONOMY_H
#define LL_LLECONOMY_H

#include "llsingleton.h"

class LLMessageSystem;

// The grid's economy data, OpenSim only: Second Life sends none, and its upload
// costs come from the benefits (LLAgentBenefits). Only OpenSim builds feed and
// read it (process_economy_data and the upload costs, under OPENSIM). Only the
// upload price is used; the other fields of the message are not.
class LLGlobalEconomy : public LLSingleton<LLGlobalEconomy>
{
    LLSINGLETON_EMPTY_CTOR(LLGlobalEconomy);

public:
    static void processEconomyData(LLMessageSystem* msg, LLGlobalEconomy* econ_data);

    S32 getPriceUpload() const { return mPriceUpload; }

private:
    S32 mPriceUpload = -1;
};

#endif
