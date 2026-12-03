/**
 * @file llimagedxt.cpp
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

#include "llimagedxt.h"
#include "llmemory.h"

#include <cstring>

namespace
{
    constexpr S32 DDS_FOURCC = 0x20534444; // "DDS "
}

//static
void LLImageDXT::checkMinWidthHeight(EFileFormat format, S32& width, S32& height)
{
    S32 mindim = (format >= FORMAT_DXT1 && format <= FORMAT_DXR5) ? 4 : 1;
    width = llmax(width, mindim);
    height = llmax(height, mindim);
}

//static
S32 LLImageDXT::formatBits(EFileFormat format)
{
    switch (format)
    {
      case FORMAT_DXT1:     return 4;
      case FORMAT_DXR1:     return 4;
      case FORMAT_I8:       return 8;
      case FORMAT_A8:       return 8;
      case FORMAT_DXT3:     return 8;
      case FORMAT_DXR3:     return 8;
      case FORMAT_DXR5:     return 8;
      case FORMAT_DXT5:     return 8;
      case FORMAT_RGB8:     return 24;
      case FORMAT_RGBA8:    return 32;
      default:              return 0;
    }
}

//static
S32 LLImageDXT::formatBytes(EFileFormat format, S32 width, S32 height)
{
    checkMinWidthHeight(format, width, height);
    S32 bytes = ((width*height*formatBits(format)+7)>>3);
    S32 aligned = (bytes+3)&~3;
    return aligned;
}

//static
S32 LLImageDXT::formatComponents(EFileFormat format)
{
    switch (format)
    {
      case FORMAT_DXT1:     return 3;
      case FORMAT_DXR1:     return 3;
      case FORMAT_I8:       return 1;
      case FORMAT_A8:       return 1;
      case FORMAT_DXT3:     return 4;
      case FORMAT_DXR3:     return 4;
      case FORMAT_DXT5:     return 4;
      case FORMAT_DXR5:     return 4;
      case FORMAT_RGB8:     return 3;
      case FORMAT_RGBA8:    return 4;
      default:              return 0;
    }
}

// static
LLImageDXT::EFileFormat LLImageDXT::getFormat(S32 fourcc)
{
    switch(fourcc)
    {
        case 0x20203849: return FORMAT_I8;
        case 0x20203841: return FORMAT_A8;
        case 0x20424752: return FORMAT_RGB8;
        case 0x41424752: return FORMAT_RGBA8;
        case 0x31525844: return FORMAT_DXR1;
        case 0x32525844: return FORMAT_DXR2;
        case 0x33525844: return FORMAT_DXR3;
        case 0x34525844: return FORMAT_DXR4;
        case 0x35525844: return FORMAT_DXR5;
        case 0x31545844: return FORMAT_DXT1;
        case 0x32545844: return FORMAT_DXT2;
        case 0x33545844: return FORMAT_DXT3;
        case 0x34545844: return FORMAT_DXT4;
        case 0x35545844: return FORMAT_DXT5;
        default: return FORMAT_UNKNOWN;
    }
}

//static
S32 LLImageDXT::getFourCC(EFileFormat format)
{
    switch(format)
    {
        case FORMAT_I8: return 0x20203849;
        case FORMAT_A8: return 0x20203841;
        case FORMAT_RGB8: return 0x20424752;
        case FORMAT_RGBA8: return 0x41424752;
        case FORMAT_DXR1: return 0x31525844;
        case FORMAT_DXR2: return 0x32525844;
        case FORMAT_DXR3: return 0x33525844;
        case FORMAT_DXR4: return 0x34525844;
        case FORMAT_DXR5: return 0x35525844;
        case FORMAT_DXT1: return 0x31545844;
        case FORMAT_DXT2: return 0x32545844;
        case FORMAT_DXT3: return 0x33545844;
        case FORMAT_DXT4: return 0x34545844;
        case FORMAT_DXT5: return 0x35545844;
        default: return 0x00000000;
    }
}

//static
void LLImageDXT::calcDiscardWidthHeight(S32 discard_level, EFileFormat format, S32& width, S32& height)
{
    while (discard_level > 0 && width > 1 && height > 1)
    {
        discard_level--;
        width >>= 1;
        height >>= 1;
    }
    checkMinWidthHeight(format, width, height);
}

//static
S32 LLImageDXT::calcNumMips(S32 width, S32 height)
{
    S32 nmips = 0;
    while (width > 0 && height > 0)
    {
        width >>= 1;
        height >>= 1;
        nmips++;
    }
    return nmips;
}

//============================================================================

LLImageDXT::LLImageDXT()
    : LLImageFormatted(IMG_CODEC_DXT)
{
}

LLImageDXT::~LLImageDXT() = default;

// virtual
bool LLImageDXT::updateData()
{
    resetLastError();

    LLImageDataLock lock(this);

    const U8* data = getData();
    const S32 data_size = getDataSize();

    if (!data || !data_size)
    {
        setLastError("LLImageDXT uninitialized");
        return false;
    }

    // The header is read by copy: the data has no alignment to speak of, and the file may be shorter than either
    // header layout.
    S32 fourcc = 0;
    if (data_size < (S32)sizeof(dxtfile_header_old_t))
    {
        setLastError("LLImageDXT: not enough data");
        return false;
    }
    memcpy(&fourcc, data, sizeof(fourcc));

    S32 width, height, miplevelmax;
    EFileFormat format;
    if (fourcc != DDS_FOURCC)
    {
        dxtfile_header_old_t header{};
        memcpy(&header, data, sizeof(header));
        mHeaderSize = sizeof(dxtfile_header_old_t);
        format = (header.format >= FORMAT_I8 && header.format <= FORMAT_DXR5) ? EFileFormat(header.format)
                                                                               : FORMAT_UNKNOWN;
        miplevelmax = llmin(header.maxlevel, MAX_IMAGE_MIP);
        width = header.maxwidth;
        height = header.maxheight;
    }
    else
    {
        if (data_size < (S32)sizeof(dxtfile_header_t))
        {
            setLastError("LLImageDXT: not enough data");
            return false;
        }
        dxtfile_header_t header{};
        memcpy(&header, data, sizeof(header));
        mHeaderSize = sizeof(dxtfile_header_t);
        format = getFormat(header.pixel_fmt.fourcc);
        miplevelmax = llmin(header.num_mips - 1, MAX_IMAGE_MIP);
        width = header.maxwidth;
        height = header.maxheight;
    }

    // Only the uncompressed formats decode (decode() and the mip layout of getMipOffset() have no compressed path)
    if (format != FORMAT_I8 && format != FORMAT_A8 && format != FORMAT_RGB8 && format != FORMAT_RGBA8)
    {
        setLastError("LLImageDXT: unsupported or compressed format");
        return false;
    }
    if (width <= 0 || height <= 0 || width > MAX_IMAGE_SIZE || height > MAX_IMAGE_SIZE)
    {
        setLastError("LLImageDXT: invalid image dimensions");
        return false;
    }
    mFileFormat = format;
    setSize(width, height, formatComponents(mFileFormat));

    S32 discard = calcDiscardLevelBytes(data_size);
    discard = llmin(discard, llmax(miplevelmax, 0));
    setDiscardLevel((S8)discard);

    return true;
}

// discard: 0 = largest (last) mip
S32 LLImageDXT::getMipOffset(S32 discard)
{
    llassert(mHeaderSize > 0);
    S32 width = getWidth(), height = getHeight();
    S32 num_mips = calcNumMips(width, height);
    discard = llclamp(discard, 0, num_mips-1);
    S32 last_mip = num_mips-1-discard;
    S32 offset = mHeaderSize;
    for (S32 mipidx = num_mips-1; mipidx >= 0; mipidx--)
    {
        if (mipidx < last_mip)
        {
            offset += formatBytes(mFileFormat, width, height);
        }
        width >>= 1;
        height >>= 1;
    }
    return offset;
}

// virtual
bool LLImageDXT::decode(LLImageRaw* raw_image, F32 time)
{
    llassert_always(raw_image);

    LLImageDataSharedLock lockIn(this);
    LLImageDataLock lockOut(raw_image);

    if (!getData() || mFileFormat == FORMAT_UNKNOWN)
    {
        setLastError("LLImageDXT trying to decode an image with no data!");
        return false;
    }

    S32 width = getWidth(), height = getHeight();
    const S32 discard = llmax((S32)mDiscardLevel, 0);
    const S32 offset = getMipOffset(discard);
    calcDiscardWidthHeight(discard, mFileFormat, width, height);
    const S32 image_size = formatBytes(mFileFormat, width, height);

    // The mip must lie inside the file. Its size is rounded up to 4 bytes; the image is the bytes before the padding.
    if ((S64)offset + image_size > getDataSize())
    {
        setLastError("LLImageDXT trying to decode an image with not enough data!");
        return false;
    }

    if (!raw_image->resize(width, height, getComponents()))
    {
        setLastError("llImageDXT failed to resize image!");
        return false;
    }
    memcpy(raw_image->getData(), getData() + offset, (size_t)width * height * getComponents());

    return true;
}

// virtual
bool LLImageDXT::encode(const LLImageRaw* raw_image, F32 time)
{
    llassert_always(raw_image);

    if (raw_image->isBufferInvalid())
    {
        setLastError("Invalid input, no buffer");
        return false;
    }

    S32 ncomponents = raw_image->getComponents();
    EFileFormat format;
    switch (ncomponents)
    {
      case 1:
        format = FORMAT_A8;
        break;
      case 3:
        format = FORMAT_RGB8;
        break;
      case 4:
        format = FORMAT_RGBA8;
        break;
      default:
        setLastError("LLImageDXT::encode: unhandled channel number");
        return false;
    }

    LLImageDataLock lock(this);

    S32 width = raw_image->getWidth();
    S32 height = raw_image->getHeight();

    setSize(width, height, ncomponents);
    mHeaderSize = sizeof(dxtfile_header_t);
    mFileFormat = format;

    S32 nmips = calcNumMips(width, height);
    S32 w = width;
    S32 h = height;

    S32 totbytes = mHeaderSize;
    for (S32 mip=0; mip<nmips; mip++)
    {
        totbytes += formatBytes(format,w,h);
        w >>= 1;
        h >>= 1;
    }

    U8* data = allocateData(totbytes);
    if (!data)
    {
        setLastError("LLImageDXT::encode: out of memory");
        return false;
    }

    dxtfile_header_t header{};
    header.fourcc = DDS_FOURCC;
    header.pixel_fmt.fourcc = getFourCC(format);
    header.num_mips = nmips;
    header.maxwidth = width;
    header.maxheight = height;
    memcpy(data, &header, sizeof(header));

    U8* prev_mipdata = nullptr;
    w = width, h = height;
    for (S32 mip=0; mip<nmips; mip++)
    {
        U8* mipdata = data + getMipOffset(mip);
        if (mip==0)
        {
            memcpy(mipdata, raw_image->getData(), (size_t)w * h * ncomponents);
        }
        else
        {
            generateMip(prev_mipdata, mipdata, w, h, ncomponents);
        }
        w >>= 1;
        h >>= 1;
        checkMinWidthHeight(format, w, h);
        prev_mipdata = mipdata;
    }

    return true;
}

// virtual
S32 LLImageDXT::calcHeaderSize()
{
    return static_cast<S32>(llmax(sizeof(dxtfile_header_old_t), sizeof(dxtfile_header_t)));
}

// virtual
S32 LLImageDXT::calcDataSize(S32 discard_level)
{
    if (mFileFormat == FORMAT_UNKNOWN)
    {
        return 0;
    }
    if (discard_level < 0)
    {
        discard_level = llmax((S32)mDiscardLevel, 0);
    }
    S32 bytes = getMipOffset(discard_level); // size of header + previous mips
    S32 w = getWidth() >> discard_level;
    S32 h = getHeight() >> discard_level;
    bytes += formatBytes(mFileFormat,w,h);
    return bytes;
}
