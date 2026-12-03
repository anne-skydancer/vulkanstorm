/**
 * @file llimagebmp.h
 * @brief Image implementation for BMP.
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

#ifndef LL_LLIMAGEBMP_H
#define LL_LLIMAGEBMP_H

#include "llimage.h"

#include <vector>

// This class compresses and decompressed BMP files

class LLImageBMP : public LLImageFormatted
{
protected:
    ~LLImageBMP() override;

public:
    LLImageBMP();

    std::string getExtension() override { return std::string("bmp"); }
    bool updateData() override;
    bool decode(LLImageRaw* raw_image, F32 decode_time) override;
    bool encode(const LLImageRaw* raw_image, F32 encode_time) override;

protected:
    bool        decodeColorTable8( U8* dst, const U8* src );
    bool        decodeTruecolor24( U8* dst, const U8* src );
    bool        decodeColorMask32( U8* dst, const U8* src );

protected:
    S32             mColorPaletteColors = 0;
    std::vector<U8> mColorPalette;          // 4 bytes (blue, green, red, unused) for each colour
    S32             mBitmapOffset = 0;      // where the pixels start; checked to be inside the data
    S32             mBitsPerPixel = 0;
    U32             mBitfieldMask[4] = {};  // rgba
    bool            mOriginAtTop = false;
};

#endif
