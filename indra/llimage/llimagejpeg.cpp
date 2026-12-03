/**
 * @file llimagejpeg.cpp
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

#include "linden_common.h"
#include "stdtypes.h"

#include "llimagejpeg.h"

#include "llerror.h"

#include <csetjmp>
#include <cstring>
#include <new>

namespace
{
    // One decode's or encode's error manager: libjpeg's own, then the point error_exit jumps back to. Each call has
    // its own, so decodes on several threads never jump into each other's stacks (a single static buffer did).
    struct ErrorManager
    {
        jpeg_error_mgr pub; // first: libjpeg holds a jpeg_error_mgr*
        jmp_buf jump;
    };

    // error_exit must not return: it hands control back to the setjmp in the caller of libjpeg
    [[noreturn]] void error_exit(j_common_ptr cinfo)
    {
        (*cinfo->err->output_message)(cinfo);
        longjmp(reinterpret_cast<ErrorManager*>(cinfo->err)->jump, 1);
    }

    // Decide whether to emit a trace or warning message.
    // msg_level is one of:
    //   -1: recoverable corrupt-data warning, may want to abort.
    //    0: important advisory messages (always display to user).
    //    1: first level of tracing detail.
    //    2,3,...: successively more detailed tracing messages.
    void emit_message(j_common_ptr cinfo, int msg_level)
    {
        jpeg_error_mgr* err = cinfo->err;
        if (msg_level < 0)
        {
            // A warning. Corrupt files may generate many: show only the first, unless trace_level >= 3, and count them all.
            if (err->num_warnings == 0 || err->trace_level >= 3)
            {
                (*err->output_message)(cinfo);
            }
            err->num_warnings++;
        }
        else if (err->trace_level >= msg_level)
        {
            // A trace message
            (*err->output_message)(cinfo);
        }
    }

    void output_message(j_common_ptr cinfo)
    {
        char buffer[JMSG_LENGTH_MAX];
        (*cinfo->err->format_message)(cinfo, buffer);
        LLImage::setLastError(buffer);
        LL_WARNS() << "LLImageJPEG " << (cinfo->is_decompressor ? "decode" : "encode") << " failed: " << buffer << LL_ENDL;
    }

    jpeg_error_mgr* init_error_manager(ErrorManager& manager)
    {
        jpeg_error_mgr* err = jpeg_std_error(&manager.pub);
        err->error_exit = &error_exit;
        err->emit_message = &emit_message;
        err->output_message = &output_message;
        return err;
    }

    // The source: the whole file, in memory.
    void init_source(j_decompress_ptr) {}
    void term_source(j_decompress_ptr) {}

    // Called only when the file has run out. As libjpeg's own sources do, it warns and inserts an end-of-image
    // marker: a file cut inside its compressed data still decodes, the missing part filled in by libjpeg (the old
    // code kept such images too), while a file cut inside its header is refused (jpeg_read_header finds no image).
    boolean fill_input_buffer(j_decompress_ptr cinfo)
    {
        static const JOCTET fake_eoi[2] = { 0xFF, JPEG_EOI };
        WARNMS(cinfo, JWRN_JPEG_EOF);
        cinfo->src->next_input_byte = fake_eoi;
        cinfo->src->bytes_in_buffer = sizeof(fake_eoi);
        return TRUE;
    }

    // Skips data (an APPn marker, say) without going past the end of the file: a skip that would is cut there, and
    // the next read finds the input empty.
    void skip_input_data(j_decompress_ptr cinfo, long num_bytes)
    {
        jpeg_source_mgr* src = cinfo->src;
        if (num_bytes <= 0)
        {
            return;
        }
        const size_t skip = llmin((size_t)num_bytes, src->bytes_in_buffer);
        src->next_input_byte += skip;
        src->bytes_in_buffer -= skip;
    }

    void set_memory_source(jpeg_decompress_struct& cinfo, const U8* data, S32 size)
    {
        cinfo.src = static_cast<jpeg_source_mgr*>(
            (*cinfo.mem->alloc_small)(reinterpret_cast<j_common_ptr>(&cinfo), JPOOL_PERMANENT, sizeof(jpeg_source_mgr)));
        cinfo.src->init_source = &init_source;
        cinfo.src->fill_input_buffer = &fill_input_buffer;
        cinfo.src->skip_input_data = &skip_input_data;
        cinfo.src->resync_to_restart = &jpeg_resync_to_restart;
        cinfo.src->term_source = &term_source;
        cinfo.src->bytes_in_buffer = size;
        cinfo.src->next_input_byte = data;
    }
}

LLImageJPEG::LLImageJPEG(S32 quality)
    : LLImageFormatted(IMG_CODEC_JPEG),
      mEncodeQuality(quality)
{
}

LLImageJPEG::~LLImageJPEG() = default;

// Between each setjmp below and the end of its libjpeg calls, no object with a destructor is made: a longjmp back
// would skip it.

bool LLImageJPEG::updateData()
{
    resetLastError();

    LLImageDataLock lock(this);

    // Check to make sure that this instance has been initialized with data
    if (!getData() || (0 == getDataSize()))
    {
        setLastError("Uninitialized instance of LLImageJPEG");
        return false;
    }

    jpeg_decompress_struct cinfo{};
    ErrorManager jerr{};
    cinfo.err = init_error_manager(jerr);
    if (setjmp(jerr.jump))
    {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    jpeg_create_decompress(&cinfo);
    set_memory_source(cinfo, getData(), getDataSize());
    jpeg_read_header(&cinfo, TRUE);
    setSize(cinfo.image_width, cinfo.image_height, 3); // Force to 3 components (RGB)
    jpeg_destroy_decompress(&cinfo);

    return true;
}

bool LLImageJPEG::decode(LLImageRaw* raw_image, F32 decode_time)
{
    llassert_always(raw_image);

    resetLastError();

    LLImageDataLock lockIn(this);
    LLImageDataLock lockOut(raw_image);

    // Check to make sure that this instance has been initialized with data
    if (!getData() || (0 == getDataSize()))
    {
        setLastError("LLImageJPEG trying to decode an image with no data!");
        return false;
    }

    jpeg_decompress_struct cinfo{};
    ErrorManager jerr{};
    cinfo.err = init_error_manager(jerr);
    if (setjmp(jerr.jump))
    {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    jpeg_create_decompress(&cinfo);
    set_memory_source(cinfo, getData(), getDataSize());

    // With our data source no read suspends, and TRUE refuses a tables-only file
    jpeg_read_header(&cinfo, TRUE);
    setSize(cinfo.image_width, cinfo.image_height, 3); // Force to 3 components (RGB)
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);

    if (cinfo.output_width != (JDIMENSION)getWidth() || cinfo.output_height != (JDIMENSION)getHeight() ||
        cinfo.output_components != 3 || !raw_image->resize(getWidth(), getHeight(), getComponents()))
    {
        setLastError("Out of memory");
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    // LLImageRaw's rows run bottom to top: the first scanline goes in the last row
    const S32 row_stride = cinfo.output_width * cinfo.output_components;
    JSAMPROW row = raw_image->getData() + row_stride * (cinfo.output_height - 1);
    while (cinfo.output_scanline < cinfo.output_height)
    {
        jpeg_read_scanlines(&cinfo, &row, 1);
        row -= row_stride;
    }

    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);

    // Corrupt-data warnings: the image is kept as libjpeg recovered it, and the warning is reported
    if (jerr.pub.num_warnings != 0)
    {
        setLastError("Unable to decode JPEG image.");
    }

    return true;
}

// The destination: mOutputBuffer, grown as libjpeg fills it; at the end the file is copied into the image's data.
// static
void LLImageJPEG::encodeInitDestination(j_compress_ptr cinfo)
{
    auto* self = static_cast<LLImageJPEG*>(cinfo->client_data);
    cinfo->dest->next_output_byte = self->mOutputBuffer.data();
    cinfo->dest->free_in_buffer = self->mOutputBuffer.size();
}

// Called when the buffer is full: doubles it. It starts as large as the raw image, so this is rare.
// static
boolean LLImageJPEG::encodeEmptyOutputBuffer(j_compress_ptr cinfo)
{
    auto* self = static_cast<LLImageJPEG*>(cinfo->client_data);
    const size_t used = self->mOutputBuffer.size();
    bool grown = true;
    try
    {
        self->mOutputBuffer.resize(used * 2);
    }
    catch (const std::bad_alloc&)
    {
        grown = false;
    }
    if (!grown)
    {
        ERREXIT(cinfo, JERR_OUT_OF_MEMORY); // outside the catch: a longjmp out of a handler would skip its cleanup
    }
    cinfo->dest->next_output_byte = self->mOutputBuffer.data() + used;
    cinfo->dest->free_in_buffer = self->mOutputBuffer.size() - used;
    return TRUE;
}

// Called by jpeg_finish_compress after all data has been written.
// static
void LLImageJPEG::encodeTermDestination(j_compress_ptr cinfo)
{
    auto* self = static_cast<LLImageJPEG*>(cinfo->client_data);
    const size_t file_bytes = self->mOutputBuffer.size() - cinfo->dest->free_in_buffer;
    U8* data = self->allocateData((S32)file_bytes);
    if (!data)
    {
        ERREXIT(cinfo, JERR_OUT_OF_MEMORY);
        return; // not reached: ERREXIT does not return, which the analysers cannot see through its function pointer
    }
    memcpy(data, self->mOutputBuffer.data(), file_bytes);
}

bool LLImageJPEG::encode(const LLImageRaw* raw_image, F32 encode_time)
{
    llassert_always(raw_image);

    resetLastError();

    if (raw_image->isBufferInvalid())
    {
        setLastError("Invalid input, no buffer");
        return false;
    }

    LLImageDataSharedLock lockIn(raw_image);
    LLImageDataLock lockOut(this);

    J_COLOR_SPACE color_space;
    switch( raw_image->getComponents() )
    {
    case 1:
        color_space = JCS_GRAYSCALE;
        break;
    case 3:
        color_space = JCS_RGB;
        break;
    default:
        setLastError("Unable to encode a JPEG image that doesn't have 1 or 3 components.");
        return false;
    }

    setSize(raw_image->getWidth(), raw_image->getHeight(), raw_image->getComponents());

    // A buffer big enough to hold the entire compressed image, and then some (encodeEmptyOutputBuffer grows it)
    try
    {
        mOutputBuffer.assign((size_t)getWidth() * getHeight() * getComponents() + 1024, 0);
    }
    catch (const std::bad_alloc&)
    {
        setLastError("Failed to allocate output buffer");
        return false;
    }

    jpeg_compress_struct cinfo{};
    ErrorManager jerr{};
    cinfo.err = init_error_manager(jerr);
    cinfo.client_data = this;
    if (setjmp(jerr.jump))
    {
        jpeg_destroy_compress(&cinfo);
        std::vector<U8>().swap(mOutputBuffer);
        return false;
    }

    jpeg_create_compress(&cinfo);
    cinfo.dest = static_cast<jpeg_destination_mgr*>(
        (*cinfo.mem->alloc_small)(reinterpret_cast<j_common_ptr>(&cinfo), JPOOL_PERMANENT, sizeof(jpeg_destination_mgr)));
    cinfo.dest->init_destination = &LLImageJPEG::encodeInitDestination;
    cinfo.dest->empty_output_buffer = &LLImageJPEG::encodeEmptyOutputBuffer;
    cinfo.dest->term_destination = &LLImageJPEG::encodeTermDestination;

    cinfo.image_width = getWidth();
    cinfo.image_height = getHeight();
    cinfo.input_components = getComponents();
    cinfo.in_color_space = color_space;
    jpeg_set_defaults(&cinfo); // after in_color_space: the defaults depend on it
    jpeg_set_quality(&cinfo, mEncodeQuality, TRUE); // limit to baseline-JPEG values

    // TRUE writes a complete interchange-JPEG file
    jpeg_start_compress(&cinfo, TRUE);

    // LLImageRaw's rows run bottom to top: the last row is the first scanline
    const S32 row_stride = getWidth() * getComponents();
    const U8* last_row_data = raw_image->getData() + (getHeight() - 1) * row_stride;
    while (cinfo.next_scanline < cinfo.image_height)
    {
        // jpeg_write_scanlines takes a non-const row, but only reads it
        auto row = const_cast<JSAMPROW>(last_row_data - (cinfo.next_scanline * row_stride));
        jpeg_write_scanlines(&cinfo, &row, 1);
    }

    jpeg_finish_compress(&cinfo); // encodeTermDestination copies the file into the image's data
    jpeg_destroy_compress(&cinfo);
    std::vector<U8>().swap(mOutputBuffer);

    return true;
}
