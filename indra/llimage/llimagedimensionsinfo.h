/**
 * @file llimagedimentionsinfo.h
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


#ifndef LL_LLIMAGEDIMENSIONSINFO_H
#define LL_LLIMAGEDIMENSIONSINFO_H

#include "llapr.h"

//-----------------------------------------------------------------------------
// LLImageDimensionsInfo
// helper class to get image dimensions WITHOUT loading image to memore
// usefull when image may be too large...
//-----------------------------------------------------------------------------
class LLImageDimensionsInfo
{
public:
    LLImageDimensionsInfo() = default;
    ~LLImageDimensionsInfo()
    {
        clean();
    }

    bool load(const std::string& src_filename,U32 codec);
    S32 getWidth() const { return mWidth;}
    S32 getHeight() const { return mHeight;}

    const std::string& getLastError() const
    {
        return mLastError;
    }

    const std::string& getWarningName() const
    {
        return mWarning;
    }

private:

    void clean()
    {
        mInfile.close();
        mWidth = 0;
        mHeight = 0;
    }

    void setLastError(const std::string& message, const std::string& filename)
    {
        std::string error = message;
        if (!filename.empty())
            error += std::string(" FILE: ") + filename;
        mLastError = error;
    }


    bool getImageDimensionsBmp();
    bool getImageDimensionsTga();
    bool getImageDimensionsPng();
    bool getImageDimensionsJpeg();

    // Big-endian 32 bits (PNG)
    S32 read_s32()
    {
        U8 p[4] = {};
        mInfile.read(p, 4);
        return (S32)((U32)p[0] << 24 | (U32)p[1] << 16 | (U32)p[2] << 8 | (U32)p[3]);
    }
    // Little-endian 32 bits (BMP)
    S32 read_reverse_s32()
    {
        U8 p[4] = {};
        mInfile.read(p, 4);
        return (S32)((U32)p[3] << 24 | (U32)p[2] << 16 | (U32)p[1] << 8 | (U32)p[0]);
    }
    // Little-endian 16 bits (TGA)
    U16 read_le_u16()
    {
        U8 p[2] = {};
        mInfile.read(p, 2);
        return (U16)(p[0] | p[1] << 8);
    }

    /// Check if the file is not shorter than min_len bytes.
    bool checkFileLength(S32 min_len);

    LLAPRFile mInfile ;
    std::string mSrcFilename;

    std::string mLastError;
    std::string mWarning;

    S32 mWidth = 0;
    S32 mHeight = 0;
};
#endif
