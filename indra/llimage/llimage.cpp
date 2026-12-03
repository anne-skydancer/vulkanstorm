/**
 * @file llimage.cpp
 * @brief Base class for images.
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

#include "llimageworker.h"
#include "llimage.h"

#include "llmath.h"
#include "v4coloru.h"

#include "llimagebmp.h"
#include "llimagetga.h"
#include "llimagej2c.h"
#include "llimagejpeg.h"
#include "llimagepng.h"
#include "llimagedxt.h"
#include "llmemory.h"

#include <cerrno> // <FS:Beq/> [FIRE-36494] Small memory allocation fail bugsplat reporting improvement

//---------------------------------------------------------------------------
// Image scaling: imlib2's fixed-point area-averaging scaler, for 1, 3 or 4 channels. Every step works on the ch
// channels of one pixel with plain loops over a constant count, which the compiler unrolls.
//---------------------------------------------------------------------------

namespace
{
template<U8 ch>
struct scale_info
{
    std::vector<S32> xpoints;
    std::vector<const U8*> ystrides;
    std::vector<S32> xapoints, yapoints;
    S32 xup_yup; // bit 0: not narrower (dstW >= srcW), bit 1: not shorter (dstH >= srcH)

    scale_info(const U8 *src, U32 srcW, U32 srcH, U32 dstW, U32 dstH, U32 srcStride)
        : xup_yup((dstW >= srcW) + ((dstH >= srcH) << 1))
    {
        calc_x_points(srcW, dstW);
        calc_y_strides(src, srcStride, srcH, dstH);
        calc_aa_points(srcW, dstW, xup_yup&1, xapoints);
        calc_aa_points(srcH, dstH, xup_yup&2, yapoints);
    }

private:
    void calc_x_points(U32 srcW, U32 dstW)
    {
        xpoints.resize(dstW+1);

        S32 val = dstW >= srcW ? 0x8000 * srcW / dstW - 0x8000 : 0;
        S32 inc = (srcW << 16) / dstW;

        for (U32 i = 0; i < dstW; ++i, val += inc)
        {
            xpoints[i] = llmax(0, val >> 16);
        }
    }

    void calc_y_strides(const U8 *src, U32 srcStride, U32 srcH, U32 dstH)
    {
        ystrides.resize(dstH+1);

        S32 val = dstH >= srcH ? 0x8000 * srcH / dstH - 0x8000 : 0;
        S32 inc = (srcH << 16) / dstH;

        for (U32 i = 0; i < dstH; ++i, val += inc)
        {
            ystrides[i] = src + llmax(0, val >> 16) * srcStride;
        }
    }

    // Scaling up: the weight (0-255) of the next source pixel, 0 at the last one. Scaling down: the weight of the
    // first source pixel in the low 16 bits and the weight of each further one in the high 16 bits.
    static void calc_aa_points(U32 srcSz, U32 dstSz, bool scale_up, std::vector<S32> &vp)
    {
        vp.resize(dstSz);

        if (scale_up)
        {
            S32 val = 0x8000 * srcSz / dstSz - 0x8000;
            S32 inc = (srcSz << 16) / dstSz;

            for (U32 i = 0; i < dstSz; ++i, val += inc)
            {
                U32 pos = val >> 16;
                if (pos >= (srcSz - 1))
                    vp[i] = 0;
                else
                    vp[i] = (val >> 8) - ((val >> 8) & 0xffffff00);
            }
        }
        else
        {
            S32 inc = (srcSz << 16) / dstSz;
            S32 Cp = ((dstSz << 14) / srcSz) + 1;

            for (U32 i = 0, val = 0; i < dstSz; ++i, val += inc)
            {
                S32 ap = ((0x100 - ((val >> 8) & 0xff)) * Cp) >> 8;
                vp[i] = ap | (Cp << 16);
            }
        }
    }
};

// acc = pix * w
template<U8 ch>
inline void set_mul(S32* acc, const U8* pix, S32 w)
{
    for (U32 c = 0; c < ch; ++c) acc[c] = pix[c] * w;
}

// acc += pix * w
template<U8 ch>
inline void add_mul(S32* acc, const U8* pix, S32 w)
{
    for (U32 c = 0; c < ch; ++c) acc[c] += pix[c] * w;
}

// acc = sum of (cx >> 5) * w, first = true starts the sum
template<U8 ch>
inline void sum_shr5_mul(S32* acc, const S32* cx, S32 w, bool first)
{
    for (U32 c = 0; c < ch; ++c) acc[c] = (first ? 0 : acc[c]) + (cx[c] >> 5) * w;
}

// *out++ = (v >> shift) & 0xff
template<U8 ch>
inline void store(U8*& out, const S32* v, S32 shift)
{
    for (U32 c = 0; c < ch; ++c) *out++ = (v[c] >> shift) & 0xff;
}

// The area average of the source pixels one destination pixel covers along one axis, in (1 << 14) of weight:
// the first pixel with weight first_w, the next ones with weight each_w while they fit, and what is left on the last.
template<U8 ch>
inline void area_sum(S32* acc, const U8* pix, S32 step, S32 first_w, S32 each_w)
{
    set_mul<ch>(acc, pix, first_w);
    pix += step;
    S32 j = (1 << 14) - first_w;
    for (; j > each_w; j -= each_w, pix += step)
    {
        add_mul<ch>(acc, pix, each_w);
    }
    if (j > 0)
    {
        add_mul<ch>(acc, pix, j);
    }
}

template<U8 ch>
void bilinear_scale(const U8 *src, U32 srcW, U32 srcH, U32 srcStride, U8 *dst, U32 dstW, U32 dstH, U32 dstStride)
{
    const scale_info<ch> info(src, srcW, srcH, dstW, dstH, srcStride);

    S32 cx[ch], comp[ch];

    if (info.xup_yup == 3)
    { // scale x/y - up: blend the 2x2 source pixels around each destination pixel
        for (U32 y = 0; y < dstH; ++y)
        {
            U8* dptr = dst + (y * dstStride);
            const U8* sptr = info.ystrides[y];
            const S32 ya = info.yapoints[y];

            if (ya > 0)
            {
                for (U32 x = 0; x < dstW; ++x)
                {
                    const S32 xa = info.xapoints[x];
                    const U8* pix = sptr + info.xpoints[x] * ch;
                    if (xa > 0)
                    {
                        set_mul<ch>(comp, pix, 256 - xa);
                        add_mul<ch>(comp, pix + ch, xa);
                        set_mul<ch>(cx, pix + srcStride + ch, xa);
                        add_mul<ch>(cx, pix + srcStride, 256 - xa);
                        for (U32 c = 0; c < ch; ++c) comp[c] = ((cx[c] * ya) + (comp[c] * (256 - ya))) >> 16;
                        store<ch>(dptr, comp, 0);
                    }
                    else
                    {
                        set_mul<ch>(comp, pix, 256 - ya);
                        for (U32 c = 0; c < ch; ++c) comp[c] = (comp[c] + pix[srcStride + c] * ya) >> 8;
                        store<ch>(dptr, comp, 0);
                    }
                }
            }
            else
            {
                for (U32 x = 0; x < dstW; ++x)
                {
                    const S32 xa = info.xapoints[x];
                    const U8* pix = sptr + info.xpoints[x] * ch;
                    if (xa > 0)
                    {
                        // A row without a vertical blend: the pixel and the next one, as imlib2 blends them
                        // (xa > 0 only when the next pixel is in the row)
                        set_mul<ch>(comp, pix, 256 - xa);
                        for (U32 c = 0; c < ch; ++c) comp[c] = (comp[c] + pix[ch + c] * xa) >> 8;
                        store<ch>(dptr, comp, 0);
                    }
                    else
                    {
                        for (U32 c = 0; c < ch; ++c) *dptr++ = pix[c];
                    }
                }
            }
        }
    }
    else if (info.xup_yup == 1)
    { // scaling down vertically (not horizontally)
        for (U32 y = 0; y < dstH; ++y)
        {
            const S32 Cy = info.yapoints[y] >> 16;
            const S32 yap = info.yapoints[y] & 0xffff;
            U8* dptr = dst + (y * dstStride);

            for (U32 x = 0; x < dstW; ++x)
            {
                const U8* pix = info.ystrides[y] + info.xpoints[x] * ch;
                area_sum<ch>(comp, pix, srcStride, yap, Cy);
                const S32 xa = info.xapoints[x];
                if (xa > 0)
                {
                    area_sum<ch>(cx, pix + ch, srcStride, yap, Cy);
                    for (U32 c = 0; c < ch; ++c) comp[c] = ((comp[c] * (256 - xa)) + (cx[c] * xa)) >> 12;
                }
                else
                {
                    for (U32 c = 0; c < ch; ++c) comp[c] >>= 4;
                }
                store<ch>(dptr, comp, 10);
            }
        }
    }
    else if (info.xup_yup == 2)
    { // scaling down horizontally (not vertically)
        for (U32 y = 0; y < dstH; ++y)
        {
            U8* dptr = dst + (y * dstStride);
            const S32 ya = info.yapoints[y];

            for (U32 x = 0; x < dstW; ++x)
            {
                const S32 Cx = info.xapoints[x] >> 16;
                const S32 xap = info.xapoints[x] & 0xffff;
                const U8* pix = info.ystrides[y] + info.xpoints[x] * ch;
                area_sum<ch>(comp, pix, ch, xap, Cx);
                if (ya > 0)
                {
                    area_sum<ch>(cx, pix + srcStride, ch, xap, Cx);
                    for (U32 c = 0; c < ch; ++c) comp[c] = ((comp[c] * (256 - ya)) + (cx[c] * ya)) >> 12;
                }
                else
                {
                    for (U32 c = 0; c < ch; ++c) comp[c] >>= 4;
                }
                store<ch>(dptr, comp, 10);
            }
        }
    }
    else
    { // scale x/y - down
        for (U32 y = 0; y < dstH; ++y)
        {
            const S32 Cy = info.yapoints[y] >> 16;
            const S32 yap = info.yapoints[y] & 0xffff;
            U8* dptr = dst + (y * dstStride);

            for (U32 x = 0; x < dstW; ++x)
            {
                const S32 Cx = info.xapoints[x] >> 16;
                const S32 xap = info.xapoints[x] & 0xffff;
                const U8* row = info.ystrides[y] + info.xpoints[x] * ch;

                // the rows as area_sum weighs the columns: the first with yap, the next with Cy, the rest last
                area_sum<ch>(cx, row, ch, xap, Cx);
                sum_shr5_mul<ch>(comp, cx, yap, true);
                row += srcStride;
                S32 j = (1 << 14) - yap;
                for (; j > Cy; j -= Cy, row += srcStride)
                {
                    area_sum<ch>(cx, row, ch, xap, Cx);
                    sum_shr5_mul<ch>(comp, cx, Cy, false);
                }
                if (j > 0)
                {
                    area_sum<ch>(cx, row, ch, xap, Cx);
                    sum_shr5_mul<ch>(comp, cx, j, false);
                }
                store<ch>(dptr, comp, 23);
            }
        }
    }
}
} // namespace

static void bilinear_scale(const U8 *src, U32 srcW, U32 srcH, U32 srcCh, U32 srcStride, U8 *dst, U32 dstW, U32 dstH, U32 dstCh, U32 dstStride)
{
    llassert(srcCh == dstCh);

    switch(srcCh)
    {
    case 1:
        bilinear_scale<1>(src, srcW, srcH, srcStride, dst, dstW, dstH, dstStride);
        break;
    case 3:
        bilinear_scale<3>(src, srcW, srcH, srcStride, dst, dstW, dstH, dstStride);
        break;
    case 4:
        bilinear_scale<4>(src, srcW, srcH, srcStride, dst, dstW, dstH, dstStride);
        break;
    default:
        llassert(!"Implement if need");
        break;
    }
}

//---------------------------------------------------------------------------
// LLImage
//---------------------------------------------------------------------------

//static
thread_local std::string LLImage::sLastThreadErrorMessage;
bool LLImage::sUseNewByteRange = false;
S32  LLImage::sMinimalReverseByteRangePercent = 75;

//static
void LLImage::initClass(bool use_new_byte_range, S32 minimal_reverse_byte_range_percent)
{
    sUseNewByteRange = use_new_byte_range;
    sMinimalReverseByteRangePercent = minimal_reverse_byte_range_percent;
}

//static
void LLImage::cleanupClass()
{
}

//static
const std::string& LLImage::getLastThreadError()
{
    static const std::string noerr("No Error");
    return sLastThreadErrorMessage.empty() ? noerr : sLastThreadErrorMessage;
}

//static
void LLImage::setLastError(const std::string& message)
{
    sLastThreadErrorMessage = message;
}

//---------------------------------------------------------------------------
// LLImageBase
//---------------------------------------------------------------------------

// <FS:Beq> [FIRE-36494] Small memory allocation fail bugsplat reporting improvement
std::atomic<U32> LLImageBase::sAllocationErrors{0};
std::atomic<LLImageBase::allocation_failure_callback_t> LLImageBase::sAllocationFailureCallback{nullptr};
thread_local bool LLImageBase::sForceAllocationFailureForTesting = false;
std::atomic<U64> LLImageBase::sNonFatalAllocationFailureCount{0};

// static
void LLImageBase::setAllocationFailureCallback(allocation_failure_callback_t callback)
{
    sAllocationFailureCallback.store(callback, std::memory_order_release);
}

// static
void LLImageBase::forceNextAllocationFailureForTesting()
{
    sForceAllocationFailureForTesting = true;
}
// static
U64 LLImageBase::getNonFatalAllocationFailureCount()
{
    return sNonFatalAllocationFailureCount.load(std::memory_order_relaxed);
}
// </FS:Beq>

LLImageBase::LLImageBase() = default;

// virtual
LLImageBase::~LLImageBase()
{
    // A destructor calls its own class's version: ~LLImageRaw and ~LLImageFormatted have run theirs already.
    LLImageBase::deleteData();
}

// virtual
void LLImageBase::dump()
{
    LL_INFOS() << "LLImageBase mComponents " << S32(mComponents)
        << " mData " << mData
        << " mDataSize " << mDataSize
        << " mWidth " << mWidth
        << " mHeight " << mHeight
        << LL_ENDL;
}

// virtual
void LLImageBase::sanityCheck()
{
    if (mWidth > MAX_IMAGE_SIZE
        || mHeight > MAX_IMAGE_SIZE
        || mDataSize > (S32)MAX_IMAGE_DATA_SIZE
        || mComponents > (S8)MAX_IMAGE_COMPONENTS
        )
    {
        // I think this is dead code anyway. Need to investigate later -Zi
        LL_WARNS() << "Failed LLImageBase::sanityCheck"
               << " width " << mWidth
               << " height " << mHeight
               << " datasize " << mDataSize
               << " components " << S32(mComponents)
               << " data " << static_cast<const void*>(mData)
               << LL_ENDL;
    }
}

// virtual
void LLImageBase::deleteData()
{
    ll_aligned_free_16(mData);
    mDataSize = 0;
    mData = nullptr;
}

// virtual
U8* LLImageBase::allocateData(S32 size)
{
    //make this function thread-safe.
    static const U32 MAX_BUFFER_SIZE = 4096 * 4096 * 16; //256 MB
    mBadBufferAllocation = false;

    if (size < 0)
    {
        size = mWidth * mHeight * mComponents;
        if (size <= 0)
        {
            LL_WARNS() << llformat("LLImageBase::allocateData called with bad dimensions: %dx%dx%d",mWidth,mHeight,(S32)mComponents) << LL_ENDL;
            mBadBufferAllocation = true;
        }
    }

    if (!mBadBufferAllocation && (size < 1 || size > MAX_BUFFER_SIZE))
    {
        LL_INFOS() << "width: " << mWidth << " height: " << mHeight << " components: " << S32(mComponents) << LL_ENDL ;
        if(mAllowOverSize)
        {
            LL_INFOS() << "Oversize: " << size << LL_ENDL ;
        }
        else
        {
            LL_WARNS() << "LLImageBase::allocateData: bad size: " << size << LL_ENDL;
            mBadBufferAllocation = true;
        }
    }

    if (!mBadBufferAllocation && (!mData || size != mDataSize))
    {
        deleteData(); // virtual
        // <FS:Beq> [FIRE-36494] Small memory allocation fail bugsplat reporting improvement
        // mData = (U8*)ll_aligned_malloc_16(size);
        if (sForceAllocationFailureForTesting) [[unlikely]]
        {
            sForceAllocationFailureForTesting = false;
            errno = ENOMEM;
            mData = nullptr;
        }
        else [[likely]]
        {
            errno = 0;
            mData = static_cast<U8*>(ll_aligned_malloc_16(size));
        }
        const S32 alloc_errno = errno;
        // </FS:Beq>
        if (!mData)
        {
            // <FS:Beq> [FIRE-36494] Small memory allocation fail bugsplat reporting improvement
            // constexpr S32 MAX_TOLERANCE = 1024 * 1024 * 4; // 4 MB
            // if (size > MAX_TOLERANCE)
            if (size > MAX_FATAL_ALLOCATION_SIZE)
            {
                sNonFatalAllocationFailureCount.fetch_add(1, std::memory_order_relaxed);
                // </FS:Beq>
                // If a big image failed to allocate, tollerate it for now.
                // It's insightfull when crash logs without obvious cause are being analyzed,
                // so a crash in a random location that normally is a mystery can get proper handling.
                LL_WARNS() << "Failed to allocate image data size [" << size << "]" << LL_ENDL;
                size = 0; // no buffer: getDataSize() must not report one
            }
            else
            {
                // <FS:Beq> [FIRE-36494] Small memory allocation fail bugsplat reporting improvement
                if (const auto callback = sAllocationFailureCallback.load(std::memory_order_acquire))
                {
                    const LLImageAllocationFailureInfo failure_info =
                    {
                        .mRequestedSize = size,
                        .mWidth = mWidth,
                        .mHeight = mHeight,
                        .mComponents = mComponents,
                        .mErrno = alloc_errno
                    };
                    try
                    {
                        callback(failure_info);
                    }
                    // Diagnostics must not replace the original allocation failure, and logging may fail too when
                    // memory is short.
                    // NOLINTNEXTLINE(bugprone-empty-catch)
                    catch (...)
                    {
                    }
                }
                // </FS:Beq>
                // We are too far gone if we can't allocate a small buffer.
                LLError::LLUserWarningMsg::showOutOfMemory();
                LL_ERRS() << "Failed to allocate image data size [" << size << "]" << LL_ENDL;
            }
        }
    }

    if (mBadBufferAllocation)
    {
        size = 0;
        mWidth = mHeight = 0;
        if (mData)
        {
            deleteData(); // virtual
            mData = nullptr;
        }
        addAllocationError();
    }
    mDataSize = size;

    return mData;
}

// virtual
U8* LLImageBase::reallocateData(S32 size)
{
    U8 *new_datap = (U8*)ll_aligned_malloc_16(size);
    if (!new_datap)
    {
        // <FS:Beq> [FIRE-36494] Small memory allocation fail bugsplat reporting improvement
        if (size > MAX_FATAL_ALLOCATION_SIZE)
        {
            sNonFatalAllocationFailureCount.fetch_add(1, std::memory_order_relaxed);
        }
        // </FS:Beq>
        LL_WARNS() << "Out of memory in LLImageBase::reallocateData, size: " << size << LL_ENDL;
        return nullptr;
    }
    if (mData)
    {
        S32 bytes = llmin(mDataSize, size);
        memcpy(new_datap, mData, bytes);    /* Flawfinder: ignore */
        ll_aligned_free_16(mData) ;
    }
    mData = new_datap;
    mDataSize = size;
    mBadBufferAllocation = false;
    return mData;
}

const U8* LLImageBase::getData() const
{
    if(mBadBufferAllocation)
    {
        LL_WARNS() << "Bad memory allocation for the image buffer!" << LL_ENDL ;
        return nullptr;
    }

    return mData;
} // read only

U8* LLImageBase::getData()
{
    if(mBadBufferAllocation)
    {
        LL_WARNS() << "Bad memory allocation for the image buffer!" << LL_ENDL;
        return nullptr;
    }

    return mData;
}

bool LLImageBase::isBufferInvalid() const
{
    return mBadBufferAllocation || mData == nullptr;
}

void LLImageBase::setSize(S32 width, S32 height, S32 ncomponents)
{
    mWidth = width;
    mHeight = height;
    mComponents = ncomponents;
}

U8* LLImageBase::allocateDataSize(S32 width, S32 height, S32 ncomponents, S32 size)
{
    setSize(width, height, ncomponents);
    return allocateData(size); // virtual
}

// <FS:ND> Report amount of failed buffer allocations
// static
void LLImageBase::addAllocationError()
{
    sAllocationErrors.fetch_add(1, std::memory_order_relaxed);
}

// static
U32 LLImageBase::getAllocationErrors()
{
    return sAllocationErrors.load(std::memory_order_relaxed);
}
//</FS:ND>

//---------------------------------------------------------------------------
// LLImageRaw
//---------------------------------------------------------------------------

std::atomic<S32> LLImageRaw::sRawImageCount{0};

LLImageRaw::LLImageRaw()
    : LLImageBase()
{
    sRawImageCount.fetch_add(1, std::memory_order_relaxed);
}

LLImageRaw::LLImageRaw(U16 width, U16 height, U8 components)
    : LLImageBase()
{
    //llassert( S32(width) * S32(height) * S32(components) <= MAX_IMAGE_DATA_SIZE );
    allocateDataSize(width, height, components);
    sRawImageCount.fetch_add(1, std::memory_order_relaxed);
}

LLImageRaw::LLImageRaw(const U8* data, U16 width, U16 height, U8 components)
    : LLImageBase()
{
    if (allocateDataSize(width, height, components))
    {
        memcpy(getData(), data, width * height * components);
    }
    sRawImageCount.fetch_add(1, std::memory_order_relaxed); // the destructor counts every LLImageRaw out
}

LLImageRaw::LLImageRaw(U8 *data, U16 width, U16 height, U8 components, bool no_copy)
    : LLImageBase()
{
    if(no_copy)
    {
        setDataAndSize(data, width, height, components);
    }
    else if(allocateDataSize(width, height, components))
    {
        memcpy(getData(), data, width*height*components);
    }
    sRawImageCount.fetch_add(1, std::memory_order_relaxed);
}

LLImageRaw::~LLImageRaw()
{
    // NOTE: ~LLimageBase() call to deleteData() calls LLImageBase::deleteData()
    //        NOT LLImageRaw::deleteData()
    LLImageRaw::deleteData();
    sRawImageCount.fetch_sub(1, std::memory_order_relaxed);
}

// virtual
U8* LLImageRaw::allocateData(S32 size)
{
    LLImageDataLock lock(this);

    U8* res = LLImageBase::allocateData(size);
    return res;
}

// virtual
U8* LLImageRaw::reallocateData(S32 size)
{
    LLImageDataLock lock(this);

    U8* res = LLImageBase::reallocateData(size);
    return res;
}

void LLImageRaw::releaseData()
{
    LLImageDataLock lock(this);

    LLImageBase::setSize(0, 0, 0);
    LLImageBase::setDataAndSize(nullptr, 0);
}

// virtual
void LLImageRaw::deleteData()
{
    LLImageDataLock lock(this);

    LLImageBase::deleteData();
}

void LLImageRaw::setDataAndSize(U8 *data, S32 width, S32 height, U8 components)
{
    LLImageDataLock lock(this);

    if(data == getData())
    {
        return ;
    }

    deleteData();

    LLImageBase::setSize(width, height, components) ;
    LLImageBase::setDataAndSize(data, width * height * components) ;
}

bool LLImageRaw::resize(U16 width, U16 height, U8 components)
{
    LLImageDataLock lock(this);

    if ((getWidth() == width) && (getHeight() == height) && (getComponents() == components) && !isBufferInvalid())
    {
        return true;
    }
    // Reallocate the data buffer.
    deleteData();

    allocateDataSize(width,height,components);

    return !isBufferInvalid();
}

bool LLImageRaw::setSubImage(U32 x_pos, U32 y_pos, U32 width, U32 height,
                             const U8 *data, U32 stride, bool reverse_y)
{
    LLImageDataLock lock(this);

    if (!getData())
    {
        return false;
    }
    if (!data)
    {
        return false;
    }

    // Should do some simple bounds checking

    U32 i;
    for (i = 0; i < height; i++)
    {
        const U32 row = reverse_y ? height - 1 - i : i;
        const U32 from_offset = row * ((stride == 0) ? width*getComponents() : stride);
        const U32 to_offset = (y_pos + i)*getWidth() + x_pos;
        memcpy(getData() + to_offset*getComponents(),       /* Flawfinder: ignore */
                data + from_offset, getComponents()*width);
    }

    return true;
}

void LLImageRaw::clear(U8 r, U8 g, U8 b, U8 a)
{
    llassert( getComponents() <= 4 );

    LLImageDataLock lock(this);

    // This is fairly bogus, but it'll do for now.
    if (isBufferInvalid())
    {
        LL_WARNS() << "Invalid image buffer" << LL_ENDL;
        return;
    }

    U8 *pos = getData();
    U32 x, y;
    for (x = 0; x < getWidth(); x++)
    {
        for (y = 0; y < getHeight(); y++)
        {
            *pos = r;
            pos++;
            if (getComponents() == 1)
            {
                continue;
            }
            *pos = g;
            pos++;
            if (getComponents() == 2)
            {
                continue;
            }
            *pos = b;
            pos++;
            if (getComponents() == 3)
            {
                continue;
            }
            *pos = a;
            pos++;
        }
    }
}

// Reverses the order of the rows in the image
void LLImageRaw::verticalFlip()
{
    LLImageDataLock lock(this);

    S32 row_bytes = getWidth() * getComponents();
    llassert(row_bytes > 0);
    std::vector<U8> line_buffer(row_bytes);
    S32 mid_row = getHeight() / 2;
    for( S32 row = 0; row < mid_row; row++ )
    {
        U8* row_a_data = getData() + row * row_bytes;
        U8* row_b_data = getData() + (getHeight() - 1 - row) * row_bytes;
        memcpy( &line_buffer[0], row_a_data,  row_bytes );
        memcpy( row_a_data,  row_b_data,  row_bytes );
        memcpy( row_b_data,  &line_buffer[0], row_bytes );
    }
}


bool LLImageRaw::checkHasTransparentPixels()
{
    if (getComponents() != 4)
    {
        return false;
    }

    U8* data = getData();
    U32 pixels = getWidth() * getHeight();

    // check alpha channel for all 255
    for (U32 i = 0; i < pixels; ++i)
    {
        if (data[i * 4 + 3] != 255)
        {
            return true;
        }
    }

    return false;
}

bool LLImageRaw::optimizeAwayAlpha()
{
    LLImageDataLock lock(this);

    if (getComponents() == 4)
    {
        U8* data = getData();
        U32 pixels = getWidth() * getHeight();

        // check alpha channel for all 255
        for (U32 i = 0; i < pixels; ++i)
        {
            if (data[i * 4 + 3] != 255)
            {
                return false;
            }
        }

        // alpha channel is all 255, make a new copy of data without alpha channel
        U8* new_data = (U8*) ll_aligned_malloc_16(getWidth() * getHeight() * 3);
        if (!new_data)
        {
            LL_WARNS() << "Out of memory: the alpha channel is kept" << LL_ENDL;
            return false;
        }

        for (U32 i = 0; i < pixels; ++i)
        {
            U32 di = i * 3;
            U32 si = i * 4;
            for (U32 j = 0; j < 3; ++j)
            {
                new_data[di+j] = data[si+j];
            }
        }

        setDataAndSize(new_data, getWidth(), getHeight(), 3);

        return true;
    }

    return false;
}

void LLImageRaw::expandToPowerOfTwo(S32 max_dim, bool scale_image)
{
    LLImageDataLock lock(this);

    // Find new sizes
    S32 new_width  = expandDimToPowerOfTwo(getWidth(), max_dim);
    S32 new_height = expandDimToPowerOfTwo(getHeight(), max_dim);

    scale( new_width, new_height, scale_image );
}

// static
S32 LLImageRaw::biasedDimToPowerOfTwo(S32 curr_dim, S32 max_dim)
{
    // Strong bias towards rounding down (to save bandwidth)
    // No bias would mean THRESHOLD == 1.5f;
    const F32 THRESHOLD = 1.75f;

    // Find new sizes
    S32 larger_dim  = max_dim;  // 2^n >= curr_dim
    S32 smaller_dim = max_dim;  // 2^(n-1) <= curr_dim
    while( (smaller_dim > curr_dim) && (smaller_dim > MIN_IMAGE_SIZE) )
    {
        larger_dim = smaller_dim;
        smaller_dim >>= 1;
    }
    return ( ((F32)curr_dim / (F32)smaller_dim) > THRESHOLD ) ? larger_dim : smaller_dim;
}

// static
S32 LLImageRaw::expandDimToPowerOfTwo(S32 curr_dim, S32 max_dim)
{
    S32 new_dim = MIN_IMAGE_SIZE;
    while( (new_dim < curr_dim) && (new_dim < max_dim) )
    {
        new_dim <<= 1;
    }
    return new_dim;
}

// static
S32 LLImageRaw::contractDimToPowerOfTwo(S32 curr_dim, S32 min_dim)
{
    S32 new_dim = MAX_IMAGE_SIZE;
    while( (new_dim > curr_dim) && (new_dim > min_dim) )
    {
        new_dim >>= 1;
    }
    return new_dim;
}

void LLImageRaw::biasedScaleToPowerOfTwo(S32 max_dim)
{
    LLImageDataLock lock(this);

    // Find new sizes
    S32 new_width  = biasedDimToPowerOfTwo(getWidth(),max_dim);
    S32 new_height = biasedDimToPowerOfTwo(getHeight(),max_dim);

    scale( new_width, new_height );
}

void LLImageRaw::copyUnscaledAlphaMask( const LLImageRaw* src, const LLColor4U& fill)
{
    LLImageRaw* dst = this;  // Just for clarity.

    LLImageDataSharedLock lockIn(src);
    LLImageDataLock lockOut(this);

    if (!validateSrcAndDst("LLImageRaw::copyUnscaledAlphaMask", src, dst))
    {
        return;
    }

    llassert( 1 == src->getComponents() );
    llassert( 4 == dst->getComponents() );
    llassert( (src->getWidth() == dst->getWidth()) && (src->getHeight() == dst->getHeight()) );

    S32 pixels = getWidth() * getHeight();
    const U8* src_data = src->getData();
    U8* dst_data = dst->getData();
    for ( S32 i = 0; i < pixels; i++ )
    {
        dst_data[0] = fill.mV[0];
        dst_data[1] = fill.mV[1];
        dst_data[2] = fill.mV[2];
        dst_data[3] = src_data[0];
        src_data += 1;
        dst_data += 4;
    }
}


// Fill the buffer with a constant color
void LLImageRaw::fill( const LLColor4U& color )
{
    LLImageDataLock lock(this);

    if (isBufferInvalid())
    {
        LL_WARNS() << "Invalid image buffer" << LL_ENDL;
        return;
    }

    S32 pixels = getWidth() * getHeight();
    if( 4 == getComponents() )
    {
        U32* data = (U32*) getData();
        U32 rgbaColor = color.asRGBA();
        for( S32 i = 0; i < pixels; i++ )
        {
            data[ i ] = rgbaColor;
        }
    }
    else
    if( 3 == getComponents() )
    {
        U8* data = getData();
        for( S32 i = 0; i < pixels; i++ )
        {
            data[0] = color.mV[0];
            data[1] = color.mV[1];
            data[2] = color.mV[2];
            data += 3;
        }
    }
}

LLPointer<LLImageRaw> LLImageRaw::duplicate()
{
    if(getNumRefs() < 2)
    {
        return this; //nobody else refences to this image, no need to duplicate.
    }

    LLImageDataSharedLock lock(this);

    //make a duplicate
    LLPointer<LLImageRaw> dup = new LLImageRaw(getData(), getWidth(), getHeight(), getComponents());
    return dup;
}

// Src and dst can be any size.  Src and dst can each have 3 or 4 components.
void LLImageRaw::copy(const LLImageRaw* src)
{
    LLImageRaw* dst = this;  // Just for clarity.

    LLImageDataSharedLock lockIn(src);
    LLImageDataLock lockOut(this);

    if (!validateSrcAndDst("LLImageRaw::copy", src, dst))
    {
        return;
    }

    if( (src->getWidth() == dst->getWidth()) && (src->getHeight() == dst->getHeight()) )
    {
        // No scaling needed
        if( src->getComponents() == dst->getComponents() )
        {
            copyUnscaled( src );
        }
        else
        if( 3 == src->getComponents() )
        {
            copyUnscaled3onto4( src );
        }
        else
        {
            // 4 == src->getComponents()
            copyUnscaled4onto3( src );
        }
    }
    else
    {
        // Scaling needed
        // No scaling needed
        if( src->getComponents() == dst->getComponents() )
        {
            copyScaled( src );
        }
        else
        if( 3 == src->getComponents() )
        {
            copyScaled3onto4( src );
        }
        else
        {
            // 4 == src->getComponents()
            copyScaled4onto3( src );
        }
    }
}

// Src and dst are same size.  Src and dst have same number of components.
void LLImageRaw::copyUnscaled(const LLImageRaw* src)
{
    LLImageRaw* dst = this;  // Just for clarity.

    LLImageDataLock lock(this);

    llassert( (1 == src->getComponents()) || (3 == src->getComponents()) || (4 == src->getComponents()) );
    llassert( src->getComponents() == dst->getComponents() );
    llassert( (src->getWidth() == dst->getWidth()) && (src->getHeight() == dst->getHeight()) );

    memcpy( dst->getData(), src->getData(), getWidth() * getHeight() * getComponents() );   /* Flawfinder: ignore */
}


// Src and dst can be any size.  Src has 3 components.  Dst has 4 components.
void LLImageRaw::copyScaled3onto4(const LLImageRaw* src)
{
    llassert( (3 == src->getComponents()) && (4 == getComponents()) );

    // Slow, but simple.  Optimize later if needed.
    LLImageRaw temp( src->getWidth(), src->getHeight(), 4);
    if (temp.isBufferInvalid())
    {
        LL_WARNS() << "Out of memory for the temporary image" << LL_ENDL;
        return;
    }
    temp.copyUnscaled3onto4( src );
    copyScaled( &temp );
}


// Src and dst can be any size.  Src has 4 components.  Dst has 3 components.
void LLImageRaw::copyScaled4onto3(const LLImageRaw* src)
{
    llassert( (4 == src->getComponents()) && (3 == getComponents()) );

    // Slow, but simple.  Optimize later if needed.
    LLImageRaw temp( src->getWidth(), src->getHeight(), 3);
    if (temp.isBufferInvalid())
    {
        LL_WARNS() << "Out of memory for the temporary image" << LL_ENDL;
        return;
    }
    temp.copyUnscaled4onto3( src );
    copyScaled( &temp );
}


// Src and dst are same size.  Src has 4 components.  Dst has 3 components.
void LLImageRaw::copyUnscaled4onto3( const LLImageRaw* src )
{
    LLImageRaw* dst = this;  // Just for clarity.

    LLImageDataLock lock(this);

    llassert( (3 == dst->getComponents()) && (4 == src->getComponents()) );
    llassert( (src->getWidth() == dst->getWidth()) && (src->getHeight() == dst->getHeight()) );

    S32 pixels = getWidth() * getHeight();
    const U8* src_data = src->getData();
    U8* dst_data = dst->getData();
    for( S32 i=0; i<pixels; i++ )
    {
        dst_data[0] = src_data[0];
        dst_data[1] = src_data[1];
        dst_data[2] = src_data[2];
        src_data += 4;
        dst_data += 3;
    }
}


// Src and dst are same size.  Src has 3 components.  Dst has 4 components.
void LLImageRaw::copyUnscaled3onto4( const LLImageRaw* src )
{
    LLImageRaw* dst = this;  // Just for clarity.

    LLImageDataLock lock(this);

    llassert( 3 == src->getComponents() );
    llassert( 4 == dst->getComponents() );
    llassert( (src->getWidth() == dst->getWidth()) && (src->getHeight() == dst->getHeight()) );

    S32 pixels = getWidth() * getHeight();
    const U8* src_data = src->getData();
    U8* dst_data = dst->getData();
    for( S32 i=0; i<pixels; i++ )
    {
        dst_data[0] = src_data[0];
        dst_data[1] = src_data[1];
        dst_data[2] = src_data[2];
        dst_data[3] = 255;
        src_data += 3;
        dst_data += 4;
    }
}


// Src and dst can be any size.  Src and dst have same number of components.
void LLImageRaw::copyScaled( const LLImageRaw* src )
{
    LLImageRaw* dst = this;  // Just for clarity.

    LLImageDataSharedLock lockIn(src);
    LLImageDataLock lockOut(this);

    if (!validateSrcAndDst("LLImageRaw::copyScaled", src, dst))
    {
        return;
    }

    llassert_always( (1 == src->getComponents()) || (3 == src->getComponents()) || (4 == src->getComponents()) );
    llassert_always( src->getComponents() == dst->getComponents() );

    if( (src->getWidth() == dst->getWidth()) && (src->getHeight() == dst->getHeight()) )
    {
        memcpy( dst->getData(), src->getData(), getWidth() * getHeight() * getComponents() );   /* Flawfinder: ignore */
        return;
    }

    bilinear_scale(
            src->getData(), src->getWidth(), src->getHeight(), src->getComponents(), src->getWidth()*src->getComponents()
        ,   dst->getData(), dst->getWidth(), dst->getHeight(), dst->getComponents(), dst->getWidth()*dst->getComponents()
    );
}


bool LLImageRaw::scale( S32 new_width, S32 new_height, bool scale_image_data )
{
    LLImageDataLock lock(this);

    S32 components = getComponents();
    if (components != 1 && components != 3 && components != 4)
    {
        LL_WARNS() << "Invalid getComponents value (" << components << ")" << LL_ENDL;
        return false;
    }

    if (isBufferInvalid())
    {
        LL_WARNS() << "Invalid image buffer" << LL_ENDL;
        return false;
    }

    S32 old_width = getWidth();
    S32 old_height = getHeight();

    if( (old_width == new_width) && (old_height == new_height) )
    {
        return true;  // Nothing to do.
    }

    // Reallocate the data buffer.

    if (scale_image_data)
    {
        S32 new_data_size = new_width * new_height * components;

        if (new_data_size > 0)
        {
            U8 *new_data = (U8*)ll_aligned_malloc_16(new_data_size);
            if(nullptr == new_data)
            {
                return false;
            }

            bilinear_scale(getData(), old_width, old_height, components, old_width*components, new_data, new_width, new_height, components, new_width*components);
            setDataAndSize(new_data, new_width, new_height, components);
        }
    }
    else try
    {
        // copy out existing image data
        S32 temp_data_size = old_width * old_height * components;
        std::vector<U8> temp_buffer(temp_data_size);
        memcpy(&temp_buffer[0], getData(), temp_data_size);

        // allocate new image data, will delete old data
        U8* new_buffer = allocateDataSize(new_width, new_height, components);

        if (!new_buffer)
        {
            LL_WARNS() << "Failed to allocate new image data buffer" << LL_ENDL;
            return false;
        }

        for( S32 row = 0; row < new_height; row++ )
        {
            if (row < old_height)
            {
                memcpy(new_buffer + (new_width * row * components), &temp_buffer[0] + (old_width *  row * components),  components * llmin(old_width, new_width));
                if (old_width < new_width)
                {
                    // pad out rest of row with black
                    memset(new_buffer + (components * ((new_width * row) +  old_width)), 0, components * (new_width - old_width));
                }
            }
            else
            {
                // pad remaining rows with black
                memset(new_buffer + (new_width * row * components), 0,  new_width * components);
            }
        }
    }
    catch (std::bad_alloc&) // for temp_buffer
    {
        LL_WARNS() << "Failed to allocate temporary image buffer" << LL_ENDL;
        return false;
    }

    return true ;
}

LLPointer<LLImageRaw> LLImageRaw::scaled(S32 new_width, S32 new_height)
{
    LLPointer<LLImageRaw> result;

    LLImageDataLock lock(this);

    S32 components = getComponents();
    if (components != 1 && components != 3 && components != 4)
    {
        LL_WARNS() << "Invalid getComponents value (" << components << ")" << LL_ENDL;
        return result;
    }

    if (isBufferInvalid())
    {
        LL_WARNS() << "Invalid image buffer" << LL_ENDL;
        return result;
    }

    S32 old_width = getWidth();
    S32 old_height = getHeight();

    if ((old_width == new_width) && (old_height == new_height))
    {
        result = new LLImageRaw(old_width, old_height, components);
        if (!result || result->isBufferInvalid())
        {
            LL_WARNS() << "Failed to allocate new image" << LL_ENDL;
            return result;
        }
        memcpy(result->getData(), getData(), getDataSize());
    }
    else
    {
        S32 new_data_size = new_width * new_height * components;

        if (new_data_size > 0)
        {
            result = new LLImageRaw(new_width, new_height, components);
            if (!result || result->isBufferInvalid())
            {
                LL_WARNS() << "Failed to allocate new image" << LL_ENDL;
                return result;
            }
            bilinear_scale(getData(), old_width, old_height, components, old_width*components, result->getData(), new_width, new_height, components, new_width*components);
        }
    }

    return result;
}

bool LLImageRaw::validateSrcAndDst(std::string_view func, const LLImageRaw* src, const LLImageRaw* dst)
{
    LLImageDataSharedLock lockIn(src);
    LLImageDataLock lockOut(dst);

    if (!src || !dst || src->isBufferInvalid() || dst->isBufferInvalid())
    {
        LL_WARNS() << func << ": Source: ";
        if (!src) LL_CONT << "Null pointer";
        else if (src->isBufferInvalid()) LL_CONT << "Invalid buffer";
        else LL_CONT << "OK";

        LL_CONT << "; Destination: ";
        if (!dst) LL_CONT << "Null pointer";
        else if (dst->isBufferInvalid()) LL_CONT << "Invalid buffer";
        else LL_CONT << "OK";
        LL_CONT << "." << LL_ENDL;

        return false;
    }
    return true;
}

//----------------------------------------------------------------------------

static struct
{
    const char* exten;
    EImageCodec codec;
}
file_extensions[] =
{
    { .exten = "bmp", .codec = IMG_CODEC_BMP },
    { .exten = "tga", .codec = IMG_CODEC_TGA },
    { .exten = "j2c", .codec = IMG_CODEC_J2C },
    { .exten = "texture", .codec = IMG_CODEC_J2C },
    { .exten = "jpg", .codec = IMG_CODEC_JPEG },
    { .exten = "jpeg", .codec = IMG_CODEC_JPEG },
    { .exten = "mip", .codec = IMG_CODEC_DXT },
    { .exten = "dxt", .codec = IMG_CODEC_DXT },
    { .exten = "png", .codec = IMG_CODEC_PNG }
};
EImageCodec LLImageBase::getCodecFromExtension(const std::string& exten)
{
    for (const auto& entry : file_extensions)
    {
        if (exten == entry.exten)
        {
            return entry.codec;
        }
    }
    return IMG_CODEC_INVALID;
}
//---------------------------------------------------------------------------
// LLImageFormatted
//---------------------------------------------------------------------------

//static
std::atomic<S64> LLImageFormatted::sGlobalFormattedMemory{0};

LLImageFormatted::LLImageFormatted(S8 codec)
    : LLImageBase(),
      mCodec(codec)
{
}

// virtual
LLImageFormatted::~LLImageFormatted()
{
    // NOTE: ~LLimageBase() call to deleteData() calls LLImageBase::deleteData()
    //        NOT LLImageFormatted::deleteData()
    LLImageFormatted::deleteData();
}

//----------------------------------------------------------------------------

//virtual
void LLImageFormatted::resetLastError()
{
    LLImage::setLastError("");
}

//virtual
void LLImageFormatted::setLastError(const std::string& message, const std::string& filename)
{
    std::string error = message;
    if (!filename.empty())
        error += std::string(" FILE: ") + filename;
    LLImage::setLastError(error);
}

//----------------------------------------------------------------------------

// static
LLImageFormatted* LLImageFormatted::createFromType(S8 codec)
{
    LLImageFormatted* image;
    switch(codec)
    {
      case IMG_CODEC_BMP:
        image = new LLImageBMP();
        break;
      case IMG_CODEC_TGA:
        image = new LLImageTGA();
        break;
      case IMG_CODEC_JPEG:
        image = new LLImageJPEG();
        break;
      case IMG_CODEC_PNG:
        image = new LLImagePNG();
        break;
      case IMG_CODEC_J2C:
        image = new LLImageJ2C();
        break;
      case IMG_CODEC_DXT:
        image = new LLImageDXT();
        break;
      default:
        image = nullptr;
        break;
    }
    return image;
}

// static
S8 LLImageFormatted::getCodecFromMimeType(std::string_view mimetype)
{
    if (mimetype == "image/bmp")
    {
        return IMG_CODEC_BMP;
    }
    else if (mimetype == "image/tga")
    {
        return IMG_CODEC_TGA;
    }
    else if (mimetype == "image/jpeg")
    {
        return IMG_CODEC_JPEG;
    }
    else if (mimetype == "image/png")
    {
        return IMG_CODEC_PNG;
    }
    else if (mimetype == "image/j2c")
    {
        return IMG_CODEC_J2C;
    }
    else if (mimetype == "image/dxt")
    {
        return IMG_CODEC_DXT;
    }
    return IMG_CODEC_INVALID;
}

// static
LLImageFormatted* LLImageFormatted::createFromMimeType(std::string_view mimetype)
{
    S8 codec = getCodecFromMimeType(mimetype);
    return createFromType(codec);
}

// static
LLImageFormatted* LLImageFormatted::loadFromMemory(const U8* data_in, U32 size, std::string_view mimetype)
{
    if (!data_in || size == 0 || size > (U32)S32_MAX)
    {
        return nullptr;
    }
    LLImageFormatted* image = createFromMimeType(mimetype);
    if (image)
    {
        U8* data = image->allocateData((S32)size);
        if (data)
        {
            memcpy(data, data_in, size);
        }
        if (!data || !image->updateData())
        {
            delete image;
            image = nullptr;
        }
    }
    return image;
}

// static
LLImageFormatted* LLImageFormatted::createFromExtension(const std::string& instring)
{
    std::string exten;
    size_t dotidx = instring.rfind('.');
    if (dotidx != std::string::npos)
    {
        exten = instring.substr(dotidx+1);
    }
    else
    {
        exten = instring;
    }
    S8 codec = getCodecFromExtension(exten);
    return createFromType(codec);
}
//----------------------------------------------------------------------------

// virtual
void LLImageFormatted::dump()
{
    LLImageBase::dump();

    LL_INFOS() << "LLImageFormatted"
            << " mDecoding " << S32(mDecoding)
            << " mCodec " << S32(mCodec)
            << LL_ENDL;
}

//----------------------------------------------------------------------------

S32 LLImageFormatted::calcDataSize(S32 discard_level)
{
    if (discard_level < 0)
    {
        // the image's own level, which is -1 until one is set: a shift by -1 is undefined, so that reads as full size
        discard_level = mDiscardLevel < 0 ? 0 : mDiscardLevel;
    }
    S32 w = getWidth() >> discard_level;
    S32 h = getHeight() >> discard_level;
    w = llmax(w, 1);
    h = llmax(h, 1);
    return w * h * getComponents();
}

S32 LLImageFormatted::calcDiscardLevelBytes(S32 bytes)
{
    llassert(bytes >= 0);
    S32 discard_level = 0;
    while (true)
    {
        S32 bytes_needed = calcDataSize(discard_level); // virtual
        if (bytes_needed <= bytes)
        {
            break;
        }
        discard_level++;
        if (discard_level > MAX_IMAGE_MIP)
        {
            return -1;
        }
    }
    return discard_level;
}


//----------------------------------------------------------------------------

// Subclasses that can handle more than 4 channels should override this function.
bool LLImageFormatted::decodeChannels(LLImageRaw* raw_image,F32  decode_time, S32 first_channel, S32 max_channel)
{
    llassert( (first_channel == 0) && (max_channel == 4) );
    return decode( raw_image, decode_time );  // Loads first 4 channels by default.
}

//----------------------------------------------------------------------------

// virtual
U8* LLImageFormatted::allocateData(S32 size)
{
    LLImageDataLock lock(this);

    U8* res = LLImageBase::allocateData(size); // calls deleteData()
    updateFormattedMemory();
    return res;
}

// virtual
U8* LLImageFormatted::reallocateData(S32 size)
{
    LLImageDataLock lock(this);

    U8* res = LLImageBase::reallocateData(size);
    updateFormattedMemory();
    return res;
}

// virtual
void LLImageFormatted::deleteData()
{
    LLImageDataLock lock(this);

    if (mDecoding)
    {
        LL_ERRS() << "LLImageFormatted::deleteData() is called during decoding" << LL_ENDL;
    }
    LLImageBase::deleteData();
    updateFormattedMemory();
}

void LLImageFormatted::updateFormattedMemory()
{
    const S32 size = getDataSize();
    sGlobalFormattedMemory.fetch_add((S64)size - mCountedSize, std::memory_order_relaxed);
    mCountedSize = size;
}

//----------------------------------------------------------------------------

// virtual
void LLImageFormatted::sanityCheck()
{
    LLImageBase::sanityCheck();

    if (mCodec >= IMG_CODEC_EOF)
    {
        // I think this is dead code anyway. Need to investigate later. -Zi
        LL_WARNS() << "Failed LLImageFormatted::sanityCheck"
               << " decoding " << S32(mDecoding)
               << " codec " << S32(mCodec)
               << LL_ENDL;
    }
}

//----------------------------------------------------------------------------

bool LLImageFormatted::copyData(U8 *data, S32 size)
{
    LLImageDataLock lock(this);

    if ( data && ((data != getData()) || (size != getDataSize())) )
    {
        deleteData();
        U8* buffer = allocateData(size);
        if (!buffer)
        {
            return false;
        }
        memcpy(buffer, data, size);  /* Flawfinder: ignore */
    }
    return true;
}

// LLImageFormatted becomes the owner of data
void LLImageFormatted::setData(U8 *data, S32 size)
{
    LLImageDataLock lock(this);

    if (data && data != getData())
    {
        deleteData();
        setDataAndSize(data, size); // Access private LLImageBase members
        updateFormattedMemory();
    }
}

void LLImageFormatted::appendData(U8 *data, S32 size)
{
    if (data)
    {
        LLImageDataLock lock(this);

        if (!getData())
        {
            setData(data, size);
        }
        else
        {
            S32 cursize = getDataSize();
            S32 newsize = cursize + size;
            if (reallocateData(newsize))
            {
                memcpy(getData() + cursize, data, size);
            }
            else
            {
                LL_WARNS() << "Out of memory: " << size << " bytes not appended" << LL_ENDL;
            }
            ll_aligned_free_16(data); // ours in both cases
        }
    }
}

//----------------------------------------------------------------------------


bool LLImageFormatted::load(const std::string &filename, int load_size)
{
    resetLastError();

    S32 file_size = 0;
    LLAPRFile infile ;
    infile.open(filename, LL_APR_RB, nullptr, &file_size);
    apr_file_t* apr_file = infile.getFileHandle();
    if (!apr_file)
    {
        setLastError("Unable to open file for reading", filename);
        return false;
    }
    if (file_size == 0)
    {
        setLastError("File is empty",filename);
        return false;
    }

    // Constrain the load size to acceptable values
    if ((load_size == 0) || (load_size > file_size))
    {
        load_size = file_size;
    }

    LLImageDataLock lock(this);

    bool res;
    U8 *data = allocateData(load_size);
    if (data)
    {
        apr_size_t bytes_read = load_size;
        apr_status_t s = apr_file_read(apr_file, data, &bytes_read); // modifies bytes_read
        if (s != APR_SUCCESS || (S32) bytes_read != load_size)
        {
            deleteData();
            setLastError("Unable to read file",filename);
            res = false;
        }
        else
        {
            res = updateData();
        }
    }
    else
    {
        setLastError("Allocation failure", filename);
        res = false;
    }

    return res;
}

bool LLImageFormatted::save(const std::string &filename)
{
    resetLastError();

    LLAPRFile outfile ;
    outfile.open(filename, LL_APR_WB);
    if (!outfile.getFileHandle())
    {
        setLastError("Unable to open file for writing", filename);
        return false;
    }

    LLImageDataSharedLock lock(this);

    S32 result = outfile.write(getData(), getDataSize());
    outfile.close() ;
    if (!getData() || result != getDataSize())
    {
        setLastError("Unable to write file", filename);
        return false;
    }
    return true;
}

S8 LLImageFormatted::getCodec() const
{
    return mCodec;
}

static void avg4_colors4(const U8* a, const U8* b, const U8* c, const U8* d, U8* dst)
{
    dst[0] = (U8)(((U32)(a[0]) + b[0] + c[0] + d[0])>>2);
    dst[1] = (U8)(((U32)(a[1]) + b[1] + c[1] + d[1])>>2);
    dst[2] = (U8)(((U32)(a[2]) + b[2] + c[2] + d[2])>>2);
    dst[3] = (U8)(((U32)(a[3]) + b[3] + c[3] + d[3])>>2);
}

static void avg4_colors3(const U8* a, const U8* b, const U8* c, const U8* d, U8* dst)
{
    dst[0] = (U8)(((U32)(a[0]) + b[0] + c[0] + d[0])>>2);
    dst[1] = (U8)(((U32)(a[1]) + b[1] + c[1] + d[1])>>2);
    dst[2] = (U8)(((U32)(a[2]) + b[2] + c[2] + d[2])>>2);
}

static void avg4_colors2(const U8* a, const U8* b, const U8* c, const U8* d, U8* dst)
{
    dst[0] = (U8)(((U32)(a[0]) + b[0] + c[0] + d[0])>>2);
    dst[1] = (U8)(((U32)(a[1]) + b[1] + c[1] + d[1])>>2);
}

void LLImageBase::setDataAndSize(U8 *data, S32 size)
{
    ll_assert_aligned(data, 16);
    mData = data;
    mDataSize = size;
}

//static
void LLImageBase::generateMip(const U8* indata, U8* mipdata, S32 width, S32 height, S32 nchannels)
{
    llassert(width > 0 && height > 0);
    U8* data = mipdata;
    S32 in_width = width*2;
    for (S32 h=0; h<height; h++)
    {
        for (S32 w=0; w<width; w++)
        {
            switch(nchannels)
            {
              case 4:
                avg4_colors4(indata, indata+4, indata+4*in_width, indata+4*in_width+4, data);
                break;
              case 3:
                avg4_colors3(indata, indata+3, indata+3*in_width, indata+3*in_width+3, data);
                break;
              case 2:
                avg4_colors2(indata, indata+2, indata+2*in_width, indata+2*in_width+2, data);
                break;
              case 1:
                *(U8*)data = (U8)(((U32)(indata[0]) + indata[1] + indata[in_width] + indata[in_width+1])>>2);
                break;
              default:
                LL_WARNS() << "generateMmip called with bad num channels: " << nchannels << LL_ENDL;
                return;
            }
            indata += nchannels*2;
            data += nchannels;
        }
        indata += nchannels*in_width; // skip odd lines
    }
}


//============================================================================

//============================================================================
