/*
 * @file llpngwrapper.h
 *
 * $LicenseInfo:firstyear=2007&license=viewerlgpl$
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

#ifndef LL_LLPNGWRAPPER_H
#define LL_LLPNGWRAPPER_H

#include "png.h"
#include "llimage.h"

#include <string>
#include <vector>

class LLPngWrapper
{
public:
    LLPngWrapper();
    ~LLPngWrapper();

    struct ImageInfo
    {
        U16 mWidth = 0;
        U16 mHeight = 0;
        U8  mComponents = 0;
    };

    bool isValidPng(const U8* src, S32 size);
    bool readPng(const U8* src, S32 dataSize, LLImageRaw* rawImage, ImageInfo *infop = nullptr);
    bool writePng(const LLImageRaw* rawImage, U8* dst, size_t destSize);
    U32  getFinalSize() const;
    const std::string& getErrorMessage() const;

private:
    void normalizeImage();
    void updateMetaData();

    // Structures for reading/writing PNG data from/to memory
    // as opposed to using a file.
    struct PngReadInfo
    {
        const U8* mData;
        size_t mOffset;
        size_t mDataSize;
    };
    struct PngWriteInfo
    {
        U8* mData;
        size_t mOffset;
        size_t mDataSize;
    };

    static void writeFlush(png_structp png_ptr);
    static void errorHandler(png_structp png_ptr, png_const_charp msg);
    static void readDataCallback(png_structp png_ptr, png_bytep dest, png_size_t length);
    static void writeDataCallback(png_structp png_ptr, png_bytep src, png_size_t length);

    void releaseResources();

    png_structp mReadPngPtr = nullptr;
    png_infop mReadInfoPtr = nullptr;
    png_structp mWritePngPtr = nullptr;
    png_infop mWriteInfoPtr = nullptr;

    std::vector<U8*> mRowPointers;

    png_uint_32 mWidth = 0;
    png_uint_32 mHeight = 0;
    S32 mBitDepth = 0;
    S32 mColorType = 0;
    S32 mChannels = 0;
    S32 mInterlaceType = 0;
    S32 mCompressionType = 0;
    S32 mFilterMethod = 0;

    U32 mFinalSize = 0;

    F64 mGamma = 0.0;

    std::string mErrorMessage;
};

#endif
