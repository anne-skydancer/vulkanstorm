/**
 * @file llimagetga.h
 * @brief Image implementation to compresses and decompressed TGA files.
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

#ifndef LL_LLIMAGETGA_H
#define LL_LLIMAGETGA_H

#include "llimage.h"

#include <vector>

// This class compresses and decompressed TGA (targa) files

// final: the file constructor reads the header through updateData()
class LLImageTGA final : public LLImageFormatted
{
protected:
    ~LLImageTGA() override;

public:
    LLImageTGA();
    LLImageTGA(const std::string& file_name);

    std::string getExtension() override { return std::string("tga"); }
    bool updateData() override;
    bool decode(LLImageRaw* raw_image, F32 decode_time=0.0) override;
    bool encode(const LLImageRaw* raw_image, F32 encode_time=0.0) override;

    bool             decodeAndProcess(LLImageRaw* raw_image, F32 domain, F32 weight);

private:
    bool             decodeTruecolor( LLImageRaw* raw_image, bool rle, bool flipped );

    bool             decodeTruecolorRle8( LLImageRaw* raw_image );
    bool             decodeTruecolorRle15( LLImageRaw* raw_image );
    bool             decodeTruecolorRle24( LLImageRaw* raw_image );
    bool             decodeTruecolorRle32( LLImageRaw* raw_image, bool &alpha_opaque );

    void             decodeTruecolorPixel15( U8* dst, const U8* src );

    bool             decodeTruecolorNonRle( LLImageRaw* raw_image, bool &alpha_opaque );

    bool             decodeColorMap( LLImageRaw* raw_image, bool rle, bool flipped );

    void             decodeColorMapPixel8(U8* dst, const U8* src);
    void             decodeColorMapPixel15(U8* dst, const U8* src);
    void             decodeColorMapPixel24(U8* dst, const U8* src);
    void             decodeColorMapPixel32(U8* dst, const U8* src);

    bool             loadFile(const std::string& file_name);

private:
    // Class specific data
    U32 mDataOffset = 0; // Offset from start of data to the actual header.

    // Data from header
    U8 mIDLength = 0;       // Length of identifier string
    U8 mColorMapType = 0;   // 0 = No Map
    U8 mImageType = 0;      // Supported: 2 = Uncompressed true color, 3 = uncompressed monochrome without colormap
    U8 mColorMapIndexLo = 0;    // First color map entry (low order byte)
    U8 mColorMapIndexHi = 0;    // First color map entry (high order byte)
    U8 mColorMapLengthLo = 0;   // Color map length (low order byte)
    U8 mColorMapLengthHi = 0;   // Color map length (high order byte)
    U8 mColorMapDepth = 0;  // Size of color map entry (15, 16, 24, or 32 bits)
    U8 mXOffsetLo = 0;      // X offset of image (low order byte)
    U8 mXOffsetHi = 0;      // X offset of image (hi order byte)
    U8 mYOffsetLo = 0;      // Y offset of image (low order byte)
    U8 mYOffsetHi = 0;      // Y offset of image (hi order byte)
    U8 mWidthLo = 0;        // Width (low order byte)
    U8 mWidthHi = 0;        // Width (hi order byte)
    U8 mHeightLo = 0;       // Height (low order byte)
    U8 mHeightHi = 0;       // Height (hi order byte)
    U8 mPixelSize = 0;      // 8, 16, 24, 32 bits per pixel
    U8 mAttributeBits = 0;  // 4 bits: number of attributes per pixel
    U8 mOriginRightBit = 0; // 1 bit: origin, 0 = left, 1 = right
    U8 mOriginTopBit = 0;   // 1 bit: origin, 0 = bottom, 1 = top
    U8 mInterleave = 0;     // 2 bits: interleaved flag, 0 = none, 1 = interleaved 2, 2 = interleaved 4

    std::vector<U8> mColorMap;  // the color map of a color-mapped image (types 1 and 9); empty otherwise
    S32     mColorMapStart = 0;
    S32     mColorMapLength = 0;
    S32     mColorMapBytesPerEntry = 0;

    bool    mIs15Bit = false;

    static const U8 s5to8bits[32];
};

#endif
