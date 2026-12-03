/**
 * @file llimagejpeg.h
 * @brief This class compresses and decompresses JPEG files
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

#ifndef LL_LLIMAGEJPEG_H
#define LL_LLIMAGEJPEG_H

#include "llimage.h"

#include <vector>

extern "C" {
#ifdef LL_USESYSTEMLIBS
# include <jpeglib.h>
# include <jerror.h>
#else
# include "jpeglib/jpeglib.h"
# include "jpeglib/jerror.h"
#endif
}

class LLImageJPEG : public LLImageFormatted
{
protected:
    ~LLImageJPEG() override;

public:
    LLImageJPEG(S32 quality = 75);

    std::string getExtension() override { return std::string("jpg"); }
    bool updateData() override;
    // false when the file cannot be decoded; corrupt-data warnings keep the image libjpeg recovered, with an error set
    bool decode(LLImageRaw* raw_image, F32 decode_time) override;
    bool encode(const LLImageRaw* raw_image, F32 encode_time) override;

private:
    // Destination callbacks registered with libjpeg
    static void     encodeInitDestination(j_compress_ptr cinfo);
    static boolean  encodeEmptyOutputBuffer(j_compress_ptr cinfo);
    static void     encodeTermDestination(j_compress_ptr cinfo);

    std::vector<U8> mOutputBuffer;      // the compressed file while encode() runs
    S32             mEncodeQuality;     // on a scale from 1 to 100
};

#endif  // LL_LLIMAGEJPEG_H
