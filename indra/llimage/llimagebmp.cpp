/**
 * @file llimagebmp.cpp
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

#include "llimagebmp.h"
#include "llerror.h"

#include "llendianswizzle.h"

#include <algorithm>
#include <bit>
#include <limits>


/**
 * @struct LLBMPHeader
 *
 * This struct helps deal with bmp files.
 */
struct LLBMPHeader
{
    S32 mSize;
    S32 mWidth;
    S32 mHeight;
    S16 mPlanes;
    S16 mBitsPerPixel;
    S16 mCompression;
    S16 mAlignmentPadding; // pads out to next word boundary
    S32 mImageSize;
    S32 mHorzPelsPerMeter;
    S32 mVertPelsPerMeter;
    S32 mNumColors;
    S32 mNumColorsImportant;
};

namespace
{
    constexpr S32 FILE_HEADER_SIZE = 14;   // "BM", file size, reserved, bitmap offset
    constexpr S32 BITMAP_HEADER_SIZE = 40; // BITMAPINFOHEADER
    constexpr U32 V4_HEADER_SIZE = 108;    // BITMAPV4HEADER; BITMAPV5HEADER and later are longer
    constexpr S32 MAX_PALETTE_COLORS = 256;

    // BMP fields are little endian and need not be aligned
    U32 read_u32(const U8* p)
    {
        return U32(p[0]) | (U32(p[1]) << 8) | (U32(p[2]) << 16) | (U32(p[3]) << 24);
    }

    U16 read_u16(const U8* p)
    {
        return U16(p[0] | (p[1] << 8));
    }

    // The shift that brings a colour mask's lowest bit to bit 0 (0 for an empty mask, which yields 0)
    U32 mask_shift(U32 mask)
    {
        return mask ? (U32)std::countr_zero(mask) : 0;
    }

    // Each row of pixels is padded to a multiple of 4 bytes
    S64 row_bytes(S32 width, S32 bytes_per_pixel)
    {
        const S64 span = (S64)width * bytes_per_pixel;
        return span + (3 * span) % 4;
    }
}

/**
 * LLImageBMP
 */
LLImageBMP::LLImageBMP()
    :
    LLImageFormatted(IMG_CODEC_BMP)
{
}

LLImageBMP::~LLImageBMP() = default;


bool LLImageBMP::updateData()
{
    resetLastError();

    LLImageDataLock lock(this);

    // Check to make sure that this instance has been initialized with data
    const U8* mdata = getData();
    const S64 data_size = getDataSize();
    if (!mdata || (0 == data_size))
    {
        setLastError("Uninitialized instance of LLImageBMP");
        return false;
    }
    if (data_size < FILE_HEADER_SIZE + BITMAP_HEADER_SIZE)
    {
        setLastError("BMP file too short for its headers");
        return false;
    }

    // Read the bitmap headers in order to get all the useful info
    // about this image

    ////////////////////////////////////////////////////////////////////
    // Part 1: "File Header"
    // 14 bytes consisting of
    // 2 bytes: either BM or BA
    // 4 bytes: file size in bytes
    // 4 bytes: reserved (always 0)
    // 4 bytes: bitmap offset (starting position of image data in bytes)
    if ((mdata[0] != 'B') || (mdata[1] != 'M'))
    {
        if ((mdata[0] == 'B') && (mdata[1] == 'A'))
        {
            setLastError("OS/2 bitmap array BMP files are not supported");
        }
        else
        {
            setLastError("Does not appear to be a bitmap file");
        }
        return false;
    }

    const U32 bitmap_offset = read_u32(mdata + 10);
    if (bitmap_offset > data_size)
    {
        setLastError("BMP pixel data offset past the end of the file");
        return false;
    }
    mBitmapOffset = (S32)bitmap_offset;

    ////////////////////////////////////////////////////////////////////
    // Part 2: "Bitmap Header"
    const U8* info = mdata + FILE_HEADER_SIZE;
    const U32 header_size = read_u32(info);
    const S32 width = (S32)read_u32(info + 4);
    const S32 signed_height = (S32)read_u32(info + 8);
    const U16 bits_per_pixel = read_u16(info + 14);
    const U32 compression = read_u32(info + 16);
    const U32 num_colors = read_u32(info + 32);

    bool windows_nt_version = false;
    bool windows_95_version = false;
    if( 12 == header_size )
    {
        setLastError("Windows 2.x and OS/2 1.x BMP files are not supported");
        return false;
    }
    else
    if( 40 == header_size )
    {
        // Windows NT when the colours are bit fields, Windows 3.x otherwise
        windows_nt_version = (3 == compression);
    }
    else
    if( 12 <= header_size && header_size <= 64 )
    {
        setLastError("OS/2 2.x BMP files are not supported");
        return false;
    }
    else
    if( V4_HEADER_SIZE <= header_size )
    {
        // BITMAPV4HEADER, BITMAPV5HEADER or greater
        // Should work as long at Microsoft maintained backwards compatibility (which they did in V4 and V5)
        windows_95_version = true;
    }

    // A negative height means the rows are stored from the top
    if (width <= 0 || signed_height == 0 || signed_height == std::numeric_limits<S32>::min())
    {
        setLastError("Invalid BMP image dimensions");
        return false;
    }
    const S32 height = signed_height < 0 ? -signed_height : signed_height;
    if (width > std::numeric_limits<U16>::max() || height > std::numeric_limits<U16>::max())
    {
        setLastError("BMP image too large");
        return false;
    }
    mOriginAtTop = signed_height < 0;

    mBitsPerPixel = bits_per_pixel;
    S32 components;
    switch( mBitsPerPixel )
    {
    case 8:
        components = 1;
        break;
    case 24:
    case 32:
        components = 3;
        break;
    case 1:
    case 4:
    case 16:
        // These are legal, but we don't support them yet.
        setLastError("Unsupported bit depth");
        return false;
    default:
        setLastError("Unrecognized bit depth");
        return false;
    }

    setSize(width, height, components);

    switch( compression )
    {
    case 0:
        // Uncompressed
        break;

    case 1:
        setLastError("8 bit RLE compression not supported.");
        return false;

    case 2:
        setLastError("4 bit RLE compression not supported.");
        return false;

    case 3:
        // Windows NT or Windows 95
        break;

    default:
        setLastError("Unsupported compression format.");
        return false;
    }

    ////////////////////////////////////////////////////////////////////
    // Part 3: Bitfield Masks and other color data (the colour space of a V4 or later header is ignored)
    std::ranges::fill(mBitfieldMask, 0);
    S64 palette_offset = FILE_HEADER_SIZE + BITMAP_HEADER_SIZE;
    if( windows_nt_version )
    {
        if( (16 != mBitsPerPixel) && (32 != mBitsPerPixel) )
        {
            setLastError("Bitfield encoding requires 16 or 32 bits per pixel.");
            return false;
        }

        if( 0 != num_colors )
        {
            setLastError("Bitfield encoding is not compatible with a color table.");
            return false;
        }

        // three masks follow the 40-byte header
        if (data_size < FILE_HEADER_SIZE + BITMAP_HEADER_SIZE + 3 * 4)
        {
            setLastError("BMP file too short for its color masks");
            return false;
        }
        for (S32 i = 0; i < 3; ++i)
        {
            mBitfieldMask[i] = read_u32(info + BITMAP_HEADER_SIZE + 4 * i);
        }
        palette_offset += 3 * 4;
    }
    else
    if( windows_95_version )
    {
        // the masks are the first four fields after the 40 bytes of BITMAPINFOHEADER, the palette follows the header
        palette_offset = FILE_HEADER_SIZE + (S64)header_size;
        if (data_size < palette_offset)
        {
            setLastError("BMP file too short for its header");
            return false;
        }
        if( 3 == compression )
        {
            for (S32 i = 0; i < 4; ++i)
            {
                mBitfieldMask[i] = read_u32(info + BITMAP_HEADER_SIZE + 4 * i);
            }
        }
    }

    ////////////////////////////////////////////////////////////////////
    // Part 4: Color Palette (optional)
    // Note: There's no color palette if there are 16 or more bits per pixel
    mColorPaletteColors = 0;
    mColorPalette.clear();
    if( mBitsPerPixel < 16 )
    {
        const U32 colors = (0 == num_colors) ? (1u << mBitsPerPixel) : num_colors;
        if (colors > MAX_PALETTE_COLORS)
        {
            setLastError("Invalid BMP color table size");
            return false;
        }
        mColorPaletteColors = (S32)colors;
    }

    if( 0 != mColorPaletteColors )
    {
        const S64 color_palette_size = (S64)mColorPaletteColors * 4;
        if (palette_offset + color_palette_size > data_size)
        {
            setLastError("BMP color table past the end of the file");
            return false;
        }
        mColorPalette.assign(mdata + palette_offset, mdata + palette_offset + color_palette_size);
    }

    return true;
}

bool LLImageBMP::decode(LLImageRaw* raw_image, F32 decode_time)
{
    llassert_always(raw_image);

    resetLastError();

    LLImageDataLock lockIn(this);
    LLImageDataLock lockOut(raw_image);

    // Check to make sure that this instance has been initialized with data
    const U8* mdata = getData();
    if (!mdata || (0 == getDataSize()))
    {
        setLastError("llimagebmp trying to decode an image with no data!");
        return false;
    }

    // the pixels must all be in the file
    S64 pixel_bytes = 0;
    switch (mBitsPerPixel)
    {
    case 8:  pixel_bytes = row_bytes(getWidth(), 1) * getHeight(); break;
    case 24: pixel_bytes = row_bytes(getWidth(), 3) * getHeight(); break;
    case 32: pixel_bytes = row_bytes(getWidth(), 4) * getHeight(); break;
    default:
        setLastError("llimagebmp: unsupported bit depth");
        return false;
    }
    if (mBitmapOffset < 0 || (S64)mBitmapOffset + pixel_bytes > getDataSize())
    {
        setLastError("llimagebmp: the pixel data runs past the end of the file");
        return false;
    }

    if (!raw_image->resize(getWidth(), getHeight(), 3))
    {
        setLastError("llimagebmp failed to resize image!");
        return false;
    }

    const U8* src = mdata + mBitmapOffset;
    U8* dst = raw_image->getData();

    bool success = false;

    switch( mBitsPerPixel )
    {
    case 8:
        if( mColorPaletteColors >= MAX_PALETTE_COLORS )
        {
            success = decodeColorTable8( dst, src );
        }
        break;

    case 24:
        success = decodeTruecolor24( dst, src );
        break;

    case 32:
        success = decodeColorMask32( dst, src );
        break;

    default: // updateData refuses every other depth
        break;
    }

    if( success && mOriginAtTop )
    {
        raw_image->verticalFlip();
    }

    return success;
}

bool LLImageBMP::decodeColorMask32( U8* dst, const U8* src )
{
    // Note: alpha is not supported

    llassert( 32 == mBitsPerPixel );

    if( !mBitfieldMask[0] && !mBitfieldMask[1] && !mBitfieldMask[2] )
    {
        // Use default values
        mBitfieldMask[0] = 0x00FF0000;
        mBitfieldMask[1] = 0x0000FF00;
        mBitfieldMask[2] = 0x000000FF;
    }

    const U32 r_shift = mask_shift( mBitfieldMask[0] );
    const U32 g_shift = mask_shift( mBitfieldMask[1] );
    const U32 b_shift = mask_shift( mBitfieldMask[2] );

    for( S32 row = 0; row < getHeight(); row++ )
    {
        for( S32 col = 0; col < getWidth(); col++ )
        {
            const U32 value = read_u32(src);
            dst[0] = U8((value & mBitfieldMask[0]) >> r_shift); // Red
            dst[1] = U8((value & mBitfieldMask[1]) >> g_shift); // Green
            dst[2] = U8((value & mBitfieldMask[2]) >> b_shift); // Blue
            src += 4;
            dst += 3;
        }
        // 4-byte pixels need no row padding
    }

    return true;
}


bool LLImageBMP::decodeColorTable8( U8* dst, const U8* src )
{
    llassert( (8 == mBitsPerPixel) && (mColorPaletteColors >= MAX_PALETTE_COLORS) );

    const S32 alignment_bytes = (S32)(row_bytes(getWidth(), 1) - getWidth());

    for( S32 row = 0; row < getHeight(); row++ )
    {
        for( S32 col = 0; col < getWidth(); col++ )
        {
            S32 index = 4 * src[0];
            dst[0] = mColorPalette[index + 2];  // Red
            dst[1] = mColorPalette[index + 1];  // Green
            dst[2] = mColorPalette[index + 0];  // Blue
            src++;
            dst += 3;
        }
        src += alignment_bytes;
    }

    return true;
}


bool LLImageBMP::decodeTruecolor24( U8* dst, const U8* src )
{
    llassert( 24 == mBitsPerPixel );
    llassert( 3 == getComponents() );
    const S32 alignment_bytes = (S32)(row_bytes(getWidth(), 3) - (S64)getWidth() * 3);

    for( S32 row = 0; row < getHeight(); row++ )
    {
        for( S32 col = 0; col < getWidth(); col++ )
        {
            dst[0] = src[2];    // Red
            dst[1] = src[1];    // Green
            dst[2] = src[0];    // Blue
            src += 3;
            dst += 3;
        }
        src += alignment_bytes;
    }

    return true;
}

bool LLImageBMP::encode(const LLImageRaw* raw_image, F32 encode_time)
{
    llassert_always(raw_image);

    resetLastError();

    LLImageDataSharedLock lockIn(raw_image);
    LLImageDataLock lockOut(this);

    S32 src_components = raw_image->getComponents();
    if (src_components < 1 || src_components > 4)
    {
        // a decoded JPEG 2000 image can have up to MAX_IMAGE_COMPONENTS; the pixels below would never be written
        setLastError("LLImageBMP: only an image of 1 to 4 channels can be saved");
        return false;
    }
    S32 dst_components =  ( src_components < 3 ) ? 1 : 3;

    if( (2 == src_components) || (4 == src_components) )
    {
        LL_INFOS() << "Dropping alpha information during BMP encoding" << LL_ENDL;
    }

    if (raw_image->isBufferInvalid())
    {
        setLastError("Invalid input, no buffer");
        return false;
    }

    setSize(raw_image->getWidth(), raw_image->getHeight(), dst_components);

    U8 magic[14];
    LLBMPHeader header{};
    int header_bytes = 14+sizeof(header);
    llassert(header_bytes == 54);
    if (getComponents() == 1)
    {
        header_bytes += 1024; // Need colour LUT.
    }
    int line_bytes = getComponents() * getWidth();
    int alignment_bytes = (3 * line_bytes) % 4;
    line_bytes += alignment_bytes;
    int file_bytes = line_bytes*getHeight() + header_bytes;

    // Allocate the new buffer for the data.
    if(!allocateData(file_bytes)) //memory allocation failed
    {
        return false ;
    }

    magic[0] = 'B'; magic[1] = 'M';
    magic[2] = (U8) file_bytes;
    magic[3] = (U8)(file_bytes>>8);
    magic[4] = (U8)(file_bytes>>16);
    magic[5] = (U8)(file_bytes>>24);
    magic[6] = magic[7] = magic[8] = magic[9] = 0;
    magic[10] = (U8) header_bytes;
    magic[11] = (U8)(header_bytes>>8);
    magic[12] = (U8)(header_bytes>>16);
    magic[13] = (U8)(header_bytes>>24);
    header.mSize = 40;
    header.mWidth = getWidth();
    header.mHeight = getHeight();
    header.mPlanes = 1;
    header.mBitsPerPixel = (getComponents()==1)?8:24;
    header.mCompression = 0;
    header.mAlignmentPadding = 0;
    header.mImageSize = 0;
#if LL_DARWIN
    header.mHorzPelsPerMeter = header.mVertPelsPerMeter = 2834; // 72dpi
#else
    header.mHorzPelsPerMeter = header.mVertPelsPerMeter = 0;
#endif
    header.mNumColors = header.mNumColorsImportant = 0;

    // convert BMP header to little endian (no-op on little endian builds)
    llendianswizzleone(header.mSize);
    llendianswizzleone(header.mWidth);
    llendianswizzleone(header.mHeight);
    llendianswizzleone(header.mPlanes);
    llendianswizzleone(header.mBitsPerPixel);
    llendianswizzleone(header.mCompression);
    llendianswizzleone(header.mAlignmentPadding);
    llendianswizzleone(header.mImageSize);
    llendianswizzleone(header.mHorzPelsPerMeter);
    llendianswizzleone(header.mVertPelsPerMeter);
    llendianswizzleone(header.mNumColors);
    llendianswizzleone(header.mNumColorsImportant);

    U8* mdata = getData();

    // Output magic, then header, then the palette table, then the data.
    U32 cur_pos = 0;
    memcpy(mdata, magic, 14);
    cur_pos += 14;
    memcpy(mdata+cur_pos, &header, 40); /* Flawfinder: ignore */
    cur_pos += 40;
    if (getComponents() == 1)
    {
        S32 n;
        for (n=0; n < 256; n++)
        {
            mdata[cur_pos++] = (U8)n;
            mdata[cur_pos++] = (U8)n;
            mdata[cur_pos++] = (U8)n;
            mdata[cur_pos++] = 0;
        }
    }

    // Need to iterate through, because we need to flip the RGB.
    const U8* src = raw_image->getData();
    U8* dst = mdata + cur_pos;

    for( S32 row = 0; row < getHeight(); row++ )
    {
        for( S32 col = 0; col < getWidth(); col++ )
        {
            switch( src_components )
            {
            case 1:
                *dst++ = *src++;
                break;
            case 2:
                {
                    U32 lum = src[0];
                    U32 alpha = src[1];
                    *dst++ = (U8)(lum * alpha / 255);
                    src += 2;
                    break;
                }
            case 3:
            case 4:
                dst[0] = src[2];
                dst[1] = src[1];
                dst[2] = src[0];
                src += src_components;
                dst += 3;
                break;
            default: // refused above
                break;
            }

        }
        for( S32 i = 0; i < alignment_bytes; i++ )
        {
            *dst++ = 0;
        }
    }

    return true;
}
