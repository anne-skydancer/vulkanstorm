/**
 * @file lltransactionflags.h
 *
 * $LicenseInfo:firstyear=2003&license=viewerlgpl$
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

#ifndef LL_LLTRANSACTIONFLAGS_H
#define LL_LLTRANSACTIONFLAGS_H

#include "stdtypes.h"

typedef U8 TransactionFlags;

constexpr TransactionFlags TRANSACTION_FLAG_SOURCE_GROUP = 1;
constexpr TransactionFlags TRANSACTION_FLAG_DEST_GROUP = 2;

constexpr TransactionFlags pack_transaction_flags(bool is_source_group, bool is_dest_group)
{
    TransactionFlags rv = 0;
    if (is_source_group) rv |= TRANSACTION_FLAG_SOURCE_GROUP;
    if (is_dest_group) rv |= TRANSACTION_FLAG_DEST_GROUP;
    return rv;
}

#endif // LL_LLTRANSACTIONFLAGS_H
