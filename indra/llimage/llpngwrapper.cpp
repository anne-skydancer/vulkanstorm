/*
 * @file llpngwrapper.cpp
 * @brief Encapsulates libpng read/write functionality.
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

#include "linden_common.h"
#include "stdtypes.h"
#include "llerror.h"

#include "llimage.h"
#include "llpngwrapper.h"

#include "llexception.h"

#include <limits>

namespace {
// Failure to load an image shouldn't crash the whole viewer.
struct PngError: public LLContinueError
{
    PngError(png_const_charp msg): LLContinueError(msg) {}
};

// LLImageRaw holds its dimensions in 16 bits; libpng's own limit is 1,000,000
constexpr png_uint_32 MAX_PNG_DIMENSION = std::numeric_limits<U16>::max();
} // anonymous namespace

// ---------------------------------------------------------------------------
// LLPngWrapper
// ---------------------------------------------------------------------------

LLPngWrapper::LLPngWrapper() = default;

LLPngWrapper::~LLPngWrapper()
{
    releaseResources();
}

// Checks the src for a valid PNG header
bool LLPngWrapper::isValidPng(const U8* src, S32 size)
{
    const int PNG_BYTES_TO_CHECK = 8;

    if (!src || size < PNG_BYTES_TO_CHECK || png_sig_cmp(src, 0, PNG_BYTES_TO_CHECK) != 0)
    {
        mErrorMessage = "Invalid or corrupt PNG file";
        return false;
    }

    return true;
}

// Called by the libpng library when a fatal encoding or decoding error
// occurs. We throw PngError and let our try/catch block clean up.
void LLPngWrapper::errorHandler(png_structp png_ptr, png_const_charp msg)
{
    LLTHROW(PngError(msg));
}

// Called by the libpng library when reading (decoding) the PNG file. We
// copy the PNG data from our internal buffer into the PNG's data buffer.
void LLPngWrapper::readDataCallback(png_structp png_ptr, png_bytep dest, png_size_t length)
{
    auto* dataInfo = static_cast<PngReadInfo*>(png_get_io_ptr(png_ptr));
    if (length > dataInfo->mDataSize - dataInfo->mOffset)
    {
        png_error(png_ptr, "Data read error. Requested data size exceeds available data size.");
        return;
    }

    memcpy(dest, dataInfo->mData + dataInfo->mOffset, length);
    dataInfo->mOffset += length;
}

// Called by the libpng library when writing (encoding) the PNG file. We
// copy the encoded result into our data buffer.
void LLPngWrapper::writeDataCallback(png_structp png_ptr, png_bytep src, png_size_t length)
{
    auto* dataInfo = static_cast<PngWriteInfo*>(png_get_io_ptr(png_ptr));
    if (length > dataInfo->mDataSize - dataInfo->mOffset)
    {
        png_error(png_ptr, "Data write error. Requested data size exceeds available data size.");
        return;
    }
    memcpy(dataInfo->mData + dataInfo->mOffset, src, length);
    dataInfo->mOffset += length;
}

// Flush the write output pointer
void LLPngWrapper::writeFlush(png_structp png_ptr)
{
    // no-op since we're just writing to memory
}

// Read the PNG file using the libpng.  The low-level interface is used here
// because we want to do various transformations (including applying gama)
// which can't be done with the high-level interface.
// The scanline also begins at the bottom of
// the image (per SecondLife conventions) instead of at the top, so we
// must assign row-pointers in "reverse" order.
bool LLPngWrapper::readPng(const U8* src, S32 dataSize, LLImageRaw* rawImage, ImageInfo *infop)
{
    try
    {
        // Create and initialize the png structures
        mReadPngPtr = png_create_read_struct(PNG_LIBPNG_VER_STRING,
            this, &errorHandler, nullptr);
        if (mReadPngPtr == nullptr)
        {
            LLTHROW(PngError("Problem creating png read structure"));
        }

        // Allocate/initialize the memory for image information.
        mReadInfoPtr = png_create_info_struct(mReadPngPtr);
        if (mReadInfoPtr == nullptr)
        {
            LLTHROW(PngError("Problem creating png info structure"));
        }

        // A larger image would be cut to 16 bits below while its rows are read at full width
        png_set_user_limits(mReadPngPtr, MAX_PNG_DIMENSION, MAX_PNG_DIMENSION);

        // Set up the input control
        PngReadInfo dataPtr{ .mData = src, .mOffset = 0, .mDataSize = dataSize > 0 ? (size_t)dataSize : 0 };

        png_set_read_fn(mReadPngPtr, &dataPtr, &readDataCallback);
        png_set_sig_bytes(mReadPngPtr, 0);

        // setup low-level read and get header information
        png_read_info(mReadPngPtr, mReadInfoPtr);
        png_get_IHDR(mReadPngPtr, mReadInfoPtr, &mWidth, &mHeight,
            &mBitDepth, &mColorType, &mInterlaceType,
            &mCompressionType, &mFilterMethod);

        // Normalize the image, then get updated image information
        // after transformations have been applied
        normalizeImage();
        updateMetaData();

        // If a raw object is supplied, read the PNG image into its
        // data space
        if (rawImage != nullptr)
        {
            LLImageDataLock lock(rawImage);

            if (!rawImage->resize(static_cast<U16>(mWidth),
                static_cast<U16>(mHeight), mChannels))
            {
                LLTHROW(PngError("Failed to resize image"));
            }
            U8 *dest = rawImage->getData();
            const size_t row_bytes = (size_t)mWidth * mChannels;

            // Set up the row pointers and read the image
            mRowPointers.resize(mHeight);
            for (U32 i=0; i < mHeight; i++)
            {
                mRowPointers[i] = dest + (mHeight-i-1)*row_bytes;
            }

            png_read_image(mReadPngPtr, mRowPointers.data());

            // Finish up, ensures all metadata are updated
            png_read_end(mReadPngPtr, nullptr);
        }

        // If an info object is supplied, copy the relevant info
        if (infop != nullptr)
        {
            infop->mHeight = static_cast<U16>(mHeight);
            infop->mWidth = static_cast<U16>(mWidth);
            infop->mComponents = static_cast<U8>(mChannels);
        }

        mFinalSize = static_cast<U32>(dataPtr.mOffset);
    }
    catch (const PngError& msg)
    {
        mErrorMessage = msg.what();
        releaseResources();
        return (false);
    }
    catch (std::bad_alloc&)
    {
        mErrorMessage = "LLPngWrapper";
        releaseResources();
        return (false);
    }
    catch (...)
    {
        mErrorMessage = "LLPngWrapper";
        releaseResources();
        LOG_UNHANDLED_EXCEPTION("");
        return (false);
    }

    // Clean up and return
    releaseResources();
    return (true);
}

// Do transformations to normalize the input to 8-bpp RGBA
void LLPngWrapper::normalizeImage()
{
    //      1. Expand any palettes
    //      2. Convert grayscales to RGB
    //      3. Create alpha layer from transparency
    //      4. Ensure 8-bpp for all images
    //      5. Set (or guess) gamma

    if (mColorType == PNG_COLOR_TYPE_PALETTE)
    {
        png_set_palette_to_rgb(mReadPngPtr);
    }
    if (mColorType == PNG_COLOR_TYPE_GRAY && mBitDepth < 8)
    {
        png_set_expand_gray_1_2_4_to_8(mReadPngPtr);
    }
    if (mColorType == PNG_COLOR_TYPE_GRAY
        || mColorType == PNG_COLOR_TYPE_GRAY_ALPHA)
    {
        png_set_gray_to_rgb(mReadPngPtr);
    }
    if (png_get_valid(mReadPngPtr, mReadInfoPtr, PNG_INFO_tRNS))
    {
        png_set_tRNS_to_alpha(mReadPngPtr);
    }
    if (mBitDepth < 8)
    {
        png_set_packing(mReadPngPtr);
    }
    else if (mBitDepth == 16)
    {
        png_set_strip_16(mReadPngPtr);
    }

    const F64 SCREEN_GAMMA = 2.2;
    if (png_get_gAMA(mReadPngPtr, mReadInfoPtr, &mGamma))
    {
        png_set_gamma(mReadPngPtr, SCREEN_GAMMA, mGamma);
    }
    else
    {
        png_set_gamma(mReadPngPtr, SCREEN_GAMMA, 1/SCREEN_GAMMA);
    }
}

// Read out the image meta-data
void LLPngWrapper::updateMetaData()
{
    png_read_update_info(mReadPngPtr, mReadInfoPtr);
    mWidth = png_get_image_width(mReadPngPtr, mReadInfoPtr);
    mHeight = png_get_image_height(mReadPngPtr, mReadInfoPtr);
    mBitDepth = png_get_bit_depth(mReadPngPtr, mReadInfoPtr);
    mColorType = png_get_color_type(mReadPngPtr, mReadInfoPtr);
    mChannels = png_get_channels(mReadPngPtr, mReadInfoPtr);
}

// Method to write raw image into PNG at dest. The raw scanline begins
// at the bottom of the image per SecondLife conventions.
bool LLPngWrapper::writePng(const LLImageRaw* rawImage, U8* dest, size_t destSize)
{
    try
    {
        U8 numComponents = rawImage->getComponents();
        switch (numComponents)
        {
        case 1:
            mColorType = PNG_COLOR_TYPE_GRAY;
            break;
        case 2:
            mColorType = PNG_COLOR_TYPE_GRAY_ALPHA;
            break;
        case 3:
            mColorType = PNG_COLOR_TYPE_RGB;
            break;
        case 4:
            mColorType = PNG_COLOR_TYPE_RGB_ALPHA;
            break;
        default:
            LLTHROW(PngError("Unsupported image: unexpected number of channels"));
        }

        mWritePngPtr = png_create_write_struct(PNG_LIBPNG_VER_STRING,
            nullptr, &errorHandler, nullptr);
        if (!mWritePngPtr)
        {
            LLTHROW(PngError("Problem creating png write structure"));
        }

        mWriteInfoPtr = png_create_info_struct(mWritePngPtr);
        if (!mWriteInfoPtr)
        {
            LLTHROW(PngError("Problem creating png info structure"));
        }

        // Setup write function
        PngWriteInfo dataPtr{ .mData = dest, .mOffset = 0, .mDataSize = destSize };
        png_set_write_fn(mWritePngPtr, &dataPtr, &writeDataCallback, &writeFlush);

        // Setup image params
        mWidth = rawImage->getWidth();
        mHeight = rawImage->getHeight();
        mBitDepth = 8;  // Fixed to 8-bpp in SL
        mChannels = numComponents;
        mInterlaceType = PNG_INTERLACE_NONE;
        mCompressionType = PNG_COMPRESSION_TYPE_DEFAULT;
        mFilterMethod = PNG_FILTER_TYPE_DEFAULT;

        // Write header
        png_set_IHDR(mWritePngPtr, mWriteInfoPtr, mWidth, mHeight,
            mBitDepth, mColorType, mInterlaceType,
            mCompressionType, mFilterMethod);

        // Get data and compute row size
        const U8* data = rawImage->getData();
        const size_t row_bytes = (size_t)mWidth * mChannels;

        // Ready to write, start with the header
        png_write_info(mWritePngPtr, mWriteInfoPtr);

        // Write image (sorry, must const-cast for libpng)
        for (U32 i=0; i < mHeight; i++)
        {
            const U8* rowPointer = data + (mHeight-1-i)*row_bytes;
            png_write_row(mWritePngPtr, const_cast<png_bytep>(rowPointer));
        }

        // Finish up
        png_write_end(mWritePngPtr, mWriteInfoPtr);
        mFinalSize = static_cast<U32>(dataPtr.mOffset);
    }
    catch (const PngError& msg)
    {
        mErrorMessage = msg.what();
        releaseResources();
        return (false);
    }

    releaseResources();
    return true;
}

// Cleanup various internal structures
void LLPngWrapper::releaseResources()
{
    if (mReadPngPtr || mReadInfoPtr)
    {
        png_destroy_read_struct(&mReadPngPtr, &mReadInfoPtr, nullptr);
        mReadPngPtr = nullptr;
        mReadInfoPtr = nullptr;
    }

    if (mWritePngPtr || mWriteInfoPtr)
    {
        png_destroy_write_struct(&mWritePngPtr, &mWriteInfoPtr);
        mWritePngPtr = nullptr;
        mWriteInfoPtr = nullptr;
    }

    mRowPointers.clear();
}

// Get final image size after compression
U32 LLPngWrapper::getFinalSize() const
{
    return mFinalSize;
}

// Get last error message, if any
const std::string& LLPngWrapper::getErrorMessage() const
{
    return mErrorMessage;
}
