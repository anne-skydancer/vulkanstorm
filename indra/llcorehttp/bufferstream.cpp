/**
 * @file bufferstream.cpp
 * @brief Implements the BufferStream adapter class
 *
 * $LicenseInfo:firstyear=2012&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2012, Linden Research, Inc.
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

#include "bufferstream.h"

#include "bufferarray.h"

#include <limits>


namespace LLCore
{

BufferArrayStreamBuf::BufferArrayStreamBuf(BufferArray * array)
    : mBufferArray(array),
      mReadCurPos(0),
      mReadCurBlock(-1),
      mReadBegin(nullptr),
      mReadCur(nullptr),
      mReadEnd(nullptr),
      mWriteCurPos(0)
{
    if (array)
    {
        array->addRef();
        mWriteCurPos = array->mLen;
    }
}


BufferArrayStreamBuf::~BufferArrayStreamBuf()
{
    if (mBufferArray)
    {
        mBufferArray->release();
        mBufferArray = nullptr;
    }
}


BufferArrayStreamBuf::int_type BufferArrayStreamBuf::underflow()
{
    if (! mBufferArray)
    {
        return traits_type::eof();
    }

    if (mReadCur == mReadEnd)
    {
        // Find the next block with actual data or leave
        // mCurBlock/mCur/mEnd unchanged if we're at the end
        // of any block chain.
        const char * new_begin(nullptr), * new_end(nullptr);
        int new_cur_block(mReadCurBlock + 1);

        while (mBufferArray->getBlockStartEnd(new_cur_block, &new_begin, &new_end))
        {
            if (new_begin != new_end)
            {
                break;
            }
            ++new_cur_block;
        }
        if (new_begin == new_end)
        {
            return traits_type::eof();
        }

        mReadCurBlock = new_cur_block;
        mReadBegin = mReadCur = new_begin;
        mReadEnd = new_end;
    }

    return traits_type::to_int_type(*mReadCur);
}


BufferArrayStreamBuf::int_type BufferArrayStreamBuf::uflow()
{
    const int_type ret(underflow());

    if (traits_type::eof() != ret)
    {
        ++mReadCur;
        ++mReadCurPos;
    }
    return ret;
}


BufferArrayStreamBuf::int_type BufferArrayStreamBuf::pbackfail(int_type ch)
{
    if (! mBufferArray)
    {
        return traits_type::eof();
    }

    if (mReadCur == mReadBegin)
    {
        // Find the previous block with actual data or leave
        // mCurBlock/mBegin/mCur/mEnd unchanged if we're at the
        // beginning of any block chain.
        const char * new_begin(nullptr), * new_end(nullptr);
        int new_cur_block(mReadCurBlock - 1);

        while (mBufferArray->getBlockStartEnd(new_cur_block, &new_begin, &new_end))
        {
            if (new_begin != new_end)
            {
                break;
            }
            --new_cur_block;
        }
        if (new_begin == new_end)
        {
            return traits_type::eof();
        }

        mReadCurBlock = new_cur_block;
        mReadBegin = new_begin;
        mReadEnd = mReadCur = new_end;
    }

    // Compare as int_type: a char above 0x7F is negative, while the
    // int_type of the same byte is not, so a putback of such a byte failed.
    if (traits_type::eof() != ch && traits_type::to_int_type(mReadCur[-1]) != ch)
    {
        return traits_type::eof();
    }
    --mReadCurPos;
    return traits_type::to_int_type(*--mReadCur);
}


std::streamsize BufferArrayStreamBuf::showmanyc()
{
    if (! mBufferArray)
    {
        return -1;
    }
    return mBufferArray->mLen - mReadCurPos;
}


BufferArrayStreamBuf::int_type BufferArrayStreamBuf::overflow(int c)
{
    if (! mBufferArray || mWriteCurPos > mBufferArray->mLen)
    {
        return traits_type::eof();
    }
    if (traits_type::eq_int_type(c, traits_type::eof()))
    {
        // Nothing to write (a flush): not an error.
        return traits_type::not_eof(c);
    }
    // The byte itself, not the first byte of an int (the wrong one on a
    // big-endian machine).
    const char ch(traits_type::to_char_type(c));
    const size_t wrote(mBufferArray->write(mWriteCurPos, &ch, 1));
    mWriteCurPos += wrote;
    return wrote ? c : traits_type::eof();
}


std::streamsize BufferArrayStreamBuf::xsputn(const char * src, std::streamsize count)
{
    if (! mBufferArray || mWriteCurPos > mBufferArray->mLen)
    {
        return 0;
    }
    const size_t wrote(mBufferArray->write(mWriteCurPos, src, count));
    mWriteCurPos += wrote;
    return wrote;
}


namespace
{

// base + off without overflow; false if it does not fit a streamoff.
bool seek_add(std::streamoff base, std::streamoff off, std::streamoff & result)
{
    if ((off > 0 && base > std::numeric_limits<std::streamoff>::max() - off) ||
        (off < 0 && base < std::numeric_limits<std::streamoff>::min() - off))
    {
        return false;
    }
    result = base + off;
    return true;
}

}  // end anonymous namespace


std::streampos BufferArrayStreamBuf::seekoff(std::streamoff off,
                                             std::ios_base::seekdir way,
                                             std::ios_base::openmode which)
{
    std::streampos ret(-1);

    if (! mBufferArray)
    {
        return ret;
    }

    if (std::ios_base::in == which)
    {
        // The new position, computed before anything is changed: a seek that
        // fails leaves the stream where it was. The end of the data is a
        // valid position (tellg() there must not move the cursor back to the
        // last byte, as the old clamp did).
        const std::streamoff size(static_cast<std::streamoff>(mBufferArray->size()));
        std::streamoff pos(0);

        switch (way)
        {
        case std::ios_base::beg:
            pos = off;
            break;

        case std::ios_base::cur:
            if (! seek_add(static_cast<std::streamoff>(mReadCurPos), off, pos))
                return ret;
            break;

        case std::ios_base::end:
            if (! seek_add(size, off, pos))
                return ret;
            break;

        default:
            return ret;
        }

        if (pos < 0 || pos > size)
        {
            return ret;
        }
        if (pos == size)
        {
            // At the end: the cursor sits at the end of the last block (none
            // if the array is empty), so that underflow() finds no more data.
            const char * start(nullptr), * end(nullptr);
            int block(-1);
            for (int i(0); mBufferArray->getBlockStartEnd(i, &start, &end); ++i)
            {
                block = i;
            }
            if (block >= 0)
            {
                mBufferArray->getBlockStartEnd(block, &start, &end);
                mReadBegin = start;
                mReadCur = mReadEnd = end;
            }
            else
            {
                mReadBegin = mReadCur = mReadEnd = nullptr;
            }
            mReadCurBlock = block;
            ret = mReadCurPos = static_cast<size_t>(pos);
            return ret;
        }
        size_t ba_offset(0);
        int block(mBufferArray->findBlock(static_cast<size_t>(pos), &ba_offset));
        if (block < 0)
            return ret;
        const char * start(nullptr), * end(nullptr);
        if (! mBufferArray->getBlockStartEnd(block, &start, &end))
            return ret;
        mReadCurBlock = block;
        mReadBegin = start;
        mReadCur = start + ba_offset;
        mReadEnd = end;
        ret = mReadCurPos = static_cast<size_t>(pos);
    }
    else if (std::ios_base::out == which)
    {
        const std::streamoff size(static_cast<std::streamoff>(mBufferArray->size()));
        std::streamoff pos(0);

        switch (way)
        {
        case std::ios_base::beg:
            pos = off;
            break;

        case std::ios_base::cur:
            if (! seek_add(static_cast<std::streamoff>(mWriteCurPos), off, pos))
                return ret;
            break;

        case std::ios_base::end:
            if (! seek_add(size, off, pos))
                return ret;
            break;

        default:
            return ret;
        }

        if (pos < 0 || pos > size)
        {
            return ret;
        }
        ret = mWriteCurPos = static_cast<size_t>(pos);
    }

    return ret;
}


BufferArrayStream::BufferArrayStream(BufferArray * ba)
    : std::iostream(&mStreamBuf),
      mStreamBuf(ba)
{}


BufferArrayStream::~BufferArrayStream() = default;


}  // end namespace LLCore


