// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file llimageformats_test.cpp
 * @brief Characterisation tests for the TGA, BMP, DXT, JPEG and PNG readers on well-formed and malformed files built in memory, and
 *        for LLImageRaw::scale against digests of the original imlib2 scaler's output.
 */

#include "linden_common.h"
#include "../test/lltut.h"
#include "../llimage.h"
#include "../llimagebmp.h"
#include "../llimagedxt.h"
#include "../llimagefilter.h"
#include "../llimagejpeg.h"
#include "../llimagepng.h"
#include "../llimagetga.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <utility>
#include <vector>

namespace
{
    // A TGA file: the 18-byte header, then the given body (ID field, color map and pixels, as the caller lays them).
    std::vector<U8> tga(U8 type, U16 w, U16 h, U8 bpp, U8 descriptor, const std::vector<U8>& body, U8 id_length = 0,
                        U8 map_type = 0, U16 map_length = 0, U8 map_depth = 0)
    {
        std::vector<U8> f = { id_length, map_type, type, 0, 0, U8(map_length), U8(map_length >> 8), map_depth,
                              0, 0, 0, 0, U8(w), U8(w >> 8), U8(h), U8(h >> 8), bpp, descriptor };
        f.insert(f.end(), body.begin(), body.end());
        return f;
    }

    template<class Image>
    LLPointer<Image> load(const std::vector<U8>& bytes)
    {
        LLPointer<Image> image = new Image();
        U8* data = image->allocateData(static_cast<S32>(bytes.size()));
        memcpy(data, bytes.data(), bytes.size());
        return image;
    }

    // Decodes a file; null when the header or the pixels are refused.
    template<class Image>
    LLPointer<LLImageRaw> decode(const std::vector<U8>& bytes)
    {
        LLPointer<Image> image = load<Image>(bytes);
        if (!image->updateData())
        {
            return nullptr;
        }
        LLPointer<LLImageRaw> raw = new LLImageRaw();
        return image->decode(raw, 0.f) ? raw : nullptr;
    }

    std::vector<U8> pixels(const LLImageRaw* raw)
    {
        return std::vector<U8>(raw->getData(), raw->getData() + raw->getDataSize());
    }

    // CRC-32 as PNG chunks use it
    U32 crc32(const U8* p, size_t n)
    {
        U32 c = 0xFFFFFFFFu;
        for (size_t i = 0; i < n; ++i)
        {
            c ^= p[i];
            for (int k = 0; k < 8; ++k)
            {
                c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
            }
        }
        return c ^ 0xFFFFFFFFu;
    }

    // A PNG signature, an IHDR chunk for an 8-bit grey image of the given size, and the start of its data
    std::vector<U8> png_header(U32 w, U32 h)
    {
        std::vector<U8> f = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13 };
        const size_t type = f.size();
        const U8 ihdr[] = { 'I', 'H', 'D', 'R', U8(w >> 24), U8(w >> 16), U8(w >> 8), U8(w),
                            U8(h >> 24), U8(h >> 16), U8(h >> 8), U8(h), 8, 0, 0, 0, 0 };
        f.insert(f.end(), std::begin(ihdr), std::end(ihdr));
        const U32 crc = crc32(f.data() + type, sizeof(ihdr));
        f.insert(f.end(), { U8(crc >> 24), U8(crc >> 16), U8(crc >> 8), U8(crc) });
        // the header of an IDAT chunk: reading the image information stops there
        f.insert(f.end(), { 0, 0, 0, 0, 'I', 'D', 'A', 'T' });
        return f;
    }

    U8 pattern(U32 i)
    {
        return U8((i * 2654435761u) >> 23);
    }

    U64 fnv1a(const LLImageRaw* raw)
    {
        U64 h = 14695981039346656037ull;
        for (S32 i = 0; i < raw->getDataSize(); ++i)
        {
            h ^= raw->getData()[i];
            h *= 1099511628211ull;
        }
        return h;
    }

    // Six 24-bit pixels as a TGA stores them (BGR), and the same pixels as LLImageRaw holds them (RGB)
    const std::vector<U8> BGR6 = { 1, 2, 3, 11, 12, 13, 21, 22, 23, 31, 32, 33, 41, 42, 43, 51, 52, 53 };
    const std::vector<U8> RGB6 = { 3, 2, 1, 13, 12, 11, 23, 22, 21, 33, 32, 31, 43, 42, 41, 53, 52, 51 };
}

namespace tut
{
    struct llimageformats_test
    {
        llimageformats_test() { LLImage::initClass(); }
        ~llimageformats_test() { LLImage::cleanupClass(); }
    };

    typedef test_group<llimageformats_test> llimageformats_t;
    typedef llimageformats_t::object llimageformats_object_t;
    tut::llimageformats_t tut_llimageformats("LLImageFormats");

    // Uncompressed true color, bottom origin: the rows as stored, BGR swapped to RGB
    template<> template<>
    void llimageformats_object_t::test<1>()
    {
        LLPointer<LLImageRaw> raw = decode<LLImageTGA>(tga(2, 3, 2, 24, 0x00, BGR6));
        ensure("decoded", raw.notNull());
        ensure_equals("components", S32(raw->getComponents()), 3);
        ensure("pixels", pixels(raw) == RGB6);
    }

    // Uncompressed true color, top origin: the rows reversed
    template<> template<>
    void llimageformats_object_t::test<2>()
    {
        LLPointer<LLImageRaw> raw = decode<LLImageTGA>(tga(2, 3, 2, 24, 0x20, BGR6));
        ensure("decoded", raw.notNull());
        std::vector<U8> flipped(RGB6.begin() + 9, RGB6.end());
        flipped.insert(flipped.end(), RGB6.begin(), RGB6.begin() + 9);
        ensure("pixels", pixels(raw) == flipped);
    }

    // Run-length true color: a repeat packet, then a literal packet
    template<> template<>
    void llimageformats_object_t::test<3>()
    {
        const std::vector<U8> body = { 0x82, 1, 2, 3, 0x02, 11, 12, 13, 21, 22, 23, 31, 32, 33 };
        LLPointer<LLImageRaw> raw = decode<LLImageTGA>(tga(10, 3, 2, 24, 0x00, body));
        ensure("decoded", raw.notNull());
        const std::vector<U8> expected = { 3, 2, 1, 3, 2, 1, 3, 2, 1, 13, 12, 11, 23, 22, 21, 33, 32, 31 };
        ensure("pixels", pixels(raw) == expected);
    }

    // A last packet longer than the pixels left is cut at the end of the image (it used to write past it)
    template<> template<>
    void llimageformats_object_t::test<4>()
    {
        const std::vector<U8> body = { 0x82, 1, 2, 3, 0xFF, 11, 12, 13, 0x7F, 21, 22, 23 };
        LLPointer<LLImageRaw> raw = decode<LLImageTGA>(tga(10, 3, 2, 24, 0x00, body));
        ensure("decoded", raw.notNull());
        const std::vector<U8> expected = { 3, 2, 1, 3, 2, 1, 3, 2, 1, 13, 12, 11, 13, 12, 11, 13, 12, 11 };
        ensure("pixels", pixels(raw) == expected);
    }

    // Run-length data that ends before the image is complete is refused (it used to read past it)
    template<> template<>
    void llimageformats_object_t::test<5>()
    {
        ensure("literal cut short", decode<LLImageTGA>(tga(10, 3, 2, 24, 0x00, { 0x82, 1, 2, 3, 0x02, 11, 12, 13, 21 })).isNull());
        ensure("repeat cut short", decode<LLImageTGA>(tga(10, 3, 2, 24, 0x00, { 0x82, 1, 2, 3, 0x82, 11 })).isNull());
        ensure("no packets", decode<LLImageTGA>(tga(10, 3, 2, 24, 0x00, {})).isNull());
        ensure("8 bit cut short", decode<LLImageTGA>(tga(11, 4, 4, 8, 0x00, { 0x8E, 7 })).isNull());
    }

    // Color-mapped images, uncompressed and run-length, bottom and top origin: the same pixels from both encodings.
    // The run-length path flipped the rows whatever the origin, so a bottom-origin image came out upside down.
    template<> template<>
    void llimageformats_object_t::test<6>()
    {
        const std::vector<U8> map = { 10, 20, 30, 40, 50, 60 }; // two BGR entries
        std::vector<U8> plain = map, rle = map;
        const std::vector<U8> indices = { 0, 1, 1, 1 };         // row 0: 0 1, row 1: 1 1
        plain.insert(plain.end(), indices.begin(), indices.end());
        const std::vector<U8> packets = { 0x01, 0, 1, 0x81, 1 };
        rle.insert(rle.end(), packets.begin(), packets.end());

        const std::vector<U8> bottom = { 30, 20, 10, 60, 50, 40, 60, 50, 40, 60, 50, 40 };
        const std::vector<U8> top = { 60, 50, 40, 60, 50, 40, 30, 20, 10, 60, 50, 40 };
        for (U8 descriptor : { U8(0x00), U8(0x20) })
        {
            const std::vector<U8>& expected = descriptor ? top : bottom;
            LLPointer<LLImageRaw> a = decode<LLImageTGA>(tga(1, 2, 2, 8, descriptor, plain, 0, 1, 2, 24));
            LLPointer<LLImageRaw> b = decode<LLImageTGA>(tga(9, 2, 2, 8, descriptor, rle, 0, 1, 2, 24));
            ensure("uncompressed decoded", a.notNull());
            ensure("run-length decoded", b.notNull());
            ensure("uncompressed pixels", pixels(a) == expected);
            ensure("run-length pixels", pixels(b) == expected);
        }
    }

    // 32-bit: an opaque image is kept as RGB, a translucent one as RGBA
    template<> template<>
    void llimageformats_object_t::test<7>()
    {
        const std::vector<U8> opaque = { 1, 2, 3, 255, 4, 5, 6, 255 };
        LLPointer<LLImageRaw> a = decode<LLImageTGA>(tga(2, 2, 1, 32, 0x08, opaque));
        ensure("opaque decoded", a.notNull());
        ensure_equals("opaque components", S32(a->getComponents()), 3);
        ensure("opaque pixels", pixels(a) == std::vector<U8>({ 3, 2, 1, 6, 5, 4 }));

        LLPointer<LLImageRaw> b = decode<LLImageTGA>(tga(10, 2, 1, 32, 0x08, { 0x81, 1, 2, 3, 128 }));
        ensure("translucent decoded", b.notNull());
        ensure_equals("translucent components", S32(b->getComponents()), 4);
        ensure("translucent pixels", pixels(b) == std::vector<U8>({ 3, 2, 1, 128, 3, 2, 1, 128 }));
    }

    // Headers that point past the end of the file are refused
    template<> template<>
    void llimageformats_object_t::test<8>()
    {
        std::vector<U8> header = tga(2, 1, 1, 24, 0x00, {});
        header.resize(10);
        ensure("short header", !load<LLImageTGA>(header)->updateData());
        ensure("ID field past the end", !load<LLImageTGA>(tga(2, 1, 1, 24, 0x00, { 1, 2, 3 }, 200))->updateData());
        ensure("color map past the end", !load<LLImageTGA>(tga(1, 1, 1, 8, 0x00, { 0 }, 0, 1, 100, 24))->updateData());
        ensure("empty color map", !load<LLImageTGA>(tga(1, 1, 1, 8, 0x00, { 0 }, 0, 1, 0, 24))->updateData());
        ensure("pixels past the end", decode<LLImageTGA>(tga(2, 3, 2, 24, 0x00, { 1, 2, 3 })).isNull());
        ensure("indices past the end", decode<LLImageTGA>(tga(1, 2, 2, 8, 0x00, { 10, 20, 30, 0 }, 0, 1, 1, 24)).isNull());
    }

    // The avatar gradient-mask path: a step at the threshold when the domain is 0, and refused on short data
    template<> template<>
    void llimageformats_object_t::test<9>()
    {
        LLPointer<LLImageTGA> mask = load<LLImageTGA>(tga(11, 2, 2, 8, 0x00, { 0x01, 0, 200, 0x81, 127 }));
        ensure("header", mask->updateData());
        LLPointer<LLImageRaw> raw = new LLImageRaw();
        ensure("processed", mask->decodeAndProcess(raw, 0.f, 0.5f));
        ensure("pixels", pixels(raw) == std::vector<U8>({ 0, 255, 255, 255 }));

        LLPointer<LLImageTGA> cut = load<LLImageTGA>(tga(11, 2, 2, 8, 0x00, { 0x01, 0, 200 }));
        ensure("short header", cut->updateData());
        ensure("short data refused", !cut->decodeAndProcess(raw, 0.f, 0.5f));
    }

    // TGA and BMP encode and decode back to the same pixels
    template<> template<>
    void llimageformats_object_t::test<10>()
    {
        LLPointer<LLImageRaw> src = new LLImageRaw(5, 3, 3);
        for (S32 i = 0; i < src->getDataSize(); ++i)
        {
            src->getData()[i] = pattern(i);
        }

        LLPointer<LLImageTGA> t = new LLImageTGA();
        ensure("TGA encoded", t->encode(src, 0.f));
        LLPointer<LLImageRaw> t_raw = decode<LLImageTGA>(std::vector<U8>(t->getData(), t->getData() + t->getDataSize()));
        ensure("TGA decoded", t_raw.notNull());
        ensure("TGA pixels", pixels(t_raw) == pixels(src));

        LLPointer<LLImageBMP> b = new LLImageBMP();
        ensure("BMP encoded", b->encode(src, 0.f));
        LLPointer<LLImageRaw> b_raw = decode<LLImageBMP>(std::vector<U8>(b->getData(), b->getData() + b->getDataSize()));
        ensure("BMP decoded", b_raw.notNull());
        ensure("BMP pixels", pixels(b_raw) == pixels(src));
    }

    // BMP files cut short, or whose header points past their end, are refused
    template<> template<>
    void llimageformats_object_t::test<11>()
    {
        LLPointer<LLImageRaw> src = new LLImageRaw(4, 4, 3);
        memset(src->getData(), 0x5A, src->getDataSize());
        LLPointer<LLImageBMP> b = new LLImageBMP();
        ensure("encoded", b->encode(src, 0.f));
        const std::vector<U8> good(b->getData(), b->getData() + b->getDataSize());
        ensure("good file decodes", decode<LLImageBMP>(good).notNull());

        std::vector<U8> header_only(good.begin(), good.begin() + 30);
        ensure("short header", !load<LLImageBMP>(header_only)->updateData());

        std::vector<U8> short_pixels(good.begin(), good.end() - 8);
        ensure("pixels past the end", decode<LLImageBMP>(short_pixels).isNull());

        std::vector<U8> far_offset = good;
        far_offset[10] = 0xFF; // bitmap data offset, little-endian
        far_offset[11] = 0xFF;
        ensure("offset past the end", !load<LLImageBMP>(far_offset)->updateData());

        std::vector<U8> not_bmp = good;
        not_bmp[0] = 'X';
        ensure("bad magic", !load<LLImageBMP>(not_bmp)->updateData());
    }

    // Scaling up, down and mixed, for 1, 3 and 4 channels: the output matches the original imlib2 scaler's, except
    // where both axes scale up: there the rows without a vertical blend now blend each pixel with the next one
    template<> template<>
    void llimageformats_object_t::test<12>()
    {
        struct Case { S32 ch, sw, sh, dw, dh; U64 digest; };
        const Case cases[] = {
            { 3, 7, 5, 16, 12, 0x2c6b5ff63d81b89cULL },
            { 4, 3, 3, 8, 8, 0xe423693408cdb941ULL },
            { 1, 5, 4, 13, 9, 0xf37cd331e06bc9dfULL },
            { 3, 64, 64, 256, 128, 0xe54adf8b855dc203ULL },
            { 3, 64, 48, 16, 12, 0xc8b571304e33d4ccULL },
            { 4, 33, 17, 7, 5, 0x86c48e879821e1f7ULL },
            { 1, 100, 80, 9, 11, 0x5800cc7c701534d0ULL },
            { 4, 256, 256, 64, 64, 0xa75cc9b27870b04eULL },
            { 3, 10, 40, 25, 7, 0x865d68f0849bec2fULL },
            { 4, 5, 30, 5, 4, 0xbb454ccd7a537598ULL },
            { 1, 8, 64, 20, 3, 0xeb50c3e133f600bdULL },
            { 3, 40, 10, 7, 25, 0x8f4520bbb2431864ULL },
            { 4, 64, 3, 5, 9, 0x21f59016e98d2234ULL },
            { 1, 30, 6, 4, 6, 0xbdd2bfb4e6322ea7ULL },
        };
        for (const Case& c : cases)
        {
            LLPointer<LLImageRaw> raw = new LLImageRaw(c.sw, c.sh, U8(c.ch));
            for (S32 i = 0; i < raw->getDataSize(); ++i)
            {
                raw->getData()[i] = pattern(i);
            }
            ensure("scaled", raw->scale(c.dw, c.dh, true));
            ensure_equals("width", S32(raw->getWidth()), c.dw);
            ensure_equals("height", S32(raw->getHeight()), c.dh);
            ensure_equals("digest", fnv1a(raw), c.digest);
        }
    }

    // DXT: an uncompressed encode decodes back to the same pixels; short files, compressed formats and oversized
    // images are refused (they used to stop the viewer with LL_ERRS, or read past the file)
    template<> template<>
    void llimageformats_object_t::test<13>()
    {
        LLPointer<LLImageRaw> src = new LLImageRaw(5, 3, 3);
        for (S32 i = 0; i < src->getDataSize(); ++i)
        {
            src->getData()[i] = pattern(i);
        }
        LLPointer<LLImageDXT> d = new LLImageDXT();
        ensure("encoded", d->encode(src, 0.f));
        const std::vector<U8> good(d->getData(), d->getData() + d->getDataSize());
        LLPointer<LLImageRaw> raw = decode<LLImageDXT>(good);
        ensure("decoded", raw.notNull());
        ensure("pixels", pixels(raw) == pixels(src));

        ensure("short file", !load<LLImageDXT>(std::vector<U8>(good.begin(), good.begin() + 8))->updateData());
        ensure("short DDS header", !load<LLImageDXT>(std::vector<U8>(good.begin(), good.begin() + 40))->updateData());

        LLImageDXT::dxtfile_header_t header;
        memcpy(&header, good.data(), sizeof(header));
        auto with = [&](const LLImageDXT::dxtfile_header_t& h)
        {
            std::vector<U8> f = good;
            memcpy(f.data(), &h, sizeof(h));
            return f;
        };
        LLImageDXT::dxtfile_header_t compressed = header;
        compressed.pixel_fmt.fourcc = LLImageDXT::getFourCC(LLImageDXT::FORMAT_DXT1);
        ensure("compressed refused", !load<LLImageDXT>(with(compressed))->updateData());
        LLImageDXT::dxtfile_header_t unknown = header;
        unknown.pixel_fmt.fourcc = 0x12345678;
        ensure("unknown refused", !load<LLImageDXT>(with(unknown))->updateData());
        LLImageDXT::dxtfile_header_t huge = header;
        huge.maxwidth = 1 << 20;
        ensure("oversized refused", !load<LLImageDXT>(with(huge))->updateData());
        LLImageDXT::dxtfile_header_t bigger = header;
        bigger.maxwidth = 64;
        bigger.maxheight = 64;
        ensure("mip past the end refused", decode<LLImageDXT>(with(bigger)).isNull());
    }

    // JPEG: an encode decodes back to an image of the same size; a file cut short, or a marker whose length runs past
    // the end, is refused (decode used to report success, and the marker skip ran past the buffer)
    template<> template<>
    void llimageformats_object_t::test<14>()
    {
        LLPointer<LLImageRaw> src = new LLImageRaw(16, 8, 3);
        for (S32 i = 0; i < src->getDataSize(); ++i)
        {
            src->getData()[i] = U8(i / 3);
        }
        LLPointer<LLImageJPEG> j = new LLImageJPEG(90);
        ensure("encoded", j->encode(src, 0.f));
        const std::vector<U8> good(j->getData(), j->getData() + j->getDataSize());
        LLPointer<LLImageRaw> raw = decode<LLImageJPEG>(good);
        ensure("decoded", raw.notNull());
        ensure_equals("width", S32(raw->getWidth()), 16);
        ensure_equals("height", S32(raw->getHeight()), 8);
        ensure_equals("components", S32(raw->getComponents()), 3);

        // cut just inside the scan: the header is whole, the compressed data is not. As with libjpeg's own sources, the
        // decode warns and keeps what it could recover; a file cut inside its header is refused.
        size_t sos = 0;
        for (size_t i = 0; i + 1 < good.size() && !sos; ++i)
        {
            if (good[i] == 0xFF && good[i + 1] == 0xDA)
            {
                sos = i;
            }
        }
        ensure("start of scan found", sos > 0 && sos + 16 < good.size());
        LLPointer<LLImageJPEG> cut = load<LLImageJPEG>(std::vector<U8>(good.begin(), good.begin() + sos + 16));
        ensure("cut header read", cut->updateData());
        LLPointer<LLImageRaw> cut_raw = new LLImageRaw();
        ensure("cut scan decoded", cut->decode(cut_raw, 0.f));
        ensure_equals("cut scan width", S32(cut_raw->getWidth()), 16);
        ensure_equals("cut scan height", S32(cut_raw->getHeight()), 8);
        ensure("cut scan reported", !LLImage::getLastThreadError().empty());
        ensure("cut header refused", !load<LLImageJPEG>(std::vector<U8>(good.begin(), good.begin() + sos))->updateData());

        // SOI, then a comment marker that claims 65535 bytes in a file of 6: libjpeg skips a comment's body straight
        // through skip_input_data, which went past the end of the file
        const std::vector<U8> long_marker = { 0xFF, 0xD8, 0xFF, 0xFE, 0xFF, 0xFF };
        ensure("long marker refused", !load<LLImageJPEG>(long_marker)->updateData());
        ensure("not a JPEG", !load<LLImageJPEG>({ 1, 2, 3, 4 })->updateData());
    }

    // PNG: an encode decodes back to the same pixels; a width past 16 bits is refused (it was cut to 16 bits for the
    // image while its rows were read at full width, past the buffer); a file shorter than the signature is refused
    template<> template<>
    void llimageformats_object_t::test<15>()
    {
        for (U8 components : { U8(3), U8(4) })
        {
            LLPointer<LLImageRaw> src = new LLImageRaw(7, 5, components);
            for (S32 i = 0; i < src->getDataSize(); ++i)
            {
                src->getData()[i] = pattern(i);
            }
            LLPointer<LLImagePNG> p = new LLImagePNG();
            ensure("encoded", p->encode(src, 0.f));
            LLPointer<LLImageRaw> raw = decode<LLImagePNG>(std::vector<U8>(p->getData(), p->getData() + p->getDataSize()));
            ensure("decoded", raw.notNull());
            ensure("pixels", pixels(raw) == pixels(src));
        }

        LLPointer<LLImagePNG> small = load<LLImagePNG>(png_header(300, 2));
        ensure("a header that fits is read", small->updateData());
        ensure_equals("width", S32(small->getWidth()), 300);
        ensure("width past 16 bits refused", !load<LLImagePNG>(png_header(70000, 1))->updateData());
        ensure("height past 16 bits refused", !load<LLImagePNG>(png_header(1, 70000))->updateData());
        ensure("short file refused", !load<LLImagePNG>({ 0x89, 'P', 'N' })->updateData());
    }
    // Filters, which LLImageFilter reads from a file: a convolution leaves an image 1 pixel wide or tall alone (it wrote
    // past it); its last row takes the stencil alpha of its own row (it took row 0's); linearize leaves a nearly
    // all-black image as it is (it read before its table, or turned every pixel white)
    template<> template<>
    void llimageformats_object_t::test<16>()
    {
        const auto run = [](const std::string& commands, const LLPointer<LLImageRaw>& raw)
        {
            const std::filesystem::path path = std::filesystem::temp_directory_path() / "llimageformats_filter.xml";
            {
                std::ofstream xml(path, std::ios::binary | std::ios::trunc);
                xml << "<llsd><array>" << commands << "</array></llsd>";
            }
            LLImageFilter filter(path.string());
            filter.executeFilter(raw);
            std::filesystem::remove(path);
        };
        const std::string blur = "<array><string>blur</string></array>";

        for (const auto& [w, h] : { std::pair{ 1, 5 }, std::pair{ 5, 1 } })
        {
            LLPointer<LLImageRaw> raw = new LLImageRaw(w, h, 3);
            for (S32 i = 0; i < raw->getDataSize(); ++i)
            {
                raw->getData()[i] = pattern(i);
            }
            const std::vector<U8> before = pixels(raw);
            run(blur, raw);
            ensure("a thin image is left alone", pixels(raw) == before);
        }

        // A vertical gradient stencil, alpha = row / 8 on an image 8 rows tall: the convolution sets the first and last
        // rows to black through it, so the first stays white and the last keeps 1/8 of its white (255 / 8 = 31).
        {
            LLPointer<LLImageRaw> raw = new LLImageRaw(4, 8, 3);
            memset(raw->getData(), 255, raw->getDataSize());
            run("<array><string>stencil</string><string>gradient</string><string>blend</string>"
                "<real>0</real><real>1</real><real>0</real><real>-1</real><real>0</real><real>1</real></array>" + blur,
                raw);
            const S32 row = 4 * 3;
            const U8* data = raw->getData();
            ensure("first row", std::all_of(data, data + row, [](U8 v) { return v == 255; }));
            ensure("last row", std::all_of(data + 7 * row, data + 8 * row, [](U8 v) { return v == 31; }));
        }

        const std::string linearize =
            "<array><string>linearize</string><real>0.01</real><real>1</real><real>1</real><real>1</real></array>";
        {
            LLPointer<LLImageRaw> raw = new LLImageRaw(10, 10, 3);
            memset(raw->getData(), 0, raw->getDataSize());
            run(linearize, raw);
            ensure("an all-black image stays black",
                   std::all_of(raw->getData(), raw->getData() + raw->getDataSize(), [](U8 v) { return v == 0; }));
        }
        {
            LLPointer<LLImageRaw> raw = new LLImageRaw(10, 10, 3);
            memset(raw->getData(), 0, raw->getDataSize());
            memset(raw->getData(), 1, 2 * 3); // 98 pixels black, 2 one level above
            const std::vector<U8> before = pixels(raw);
            run(linearize, raw);
            ensure("a nearly black image is left as it is", pixels(raw) == before);
        }
    }

    // calcDataSize reads an image's unset discard level (-1) as full size (it shifted by -1); the BMP encoder refuses an
    // image of more than 4 channels (it wrote the header and left the pixels unwritten)
    template<> template<>
    void llimageformats_object_t::test<17>()
    {
        LLPointer<LLImageRaw> raw = new LLImageRaw(4, 2, 3);
        memset(raw->getData(), 128, raw->getDataSize());
        LLPointer<LLImageBMP> bmp = new LLImageBMP();
        ensure("encoded", bmp->encode(raw, 0.f));
        ensure_equals("discard level unset", (S32)bmp->getDiscardLevel(), -1);
        ensure_equals("unset level: full size", bmp->calcDataSize(-1), 4 * 2 * 3);
        ensure_equals("level 0", bmp->calcDataSize(0), 4 * 2 * 3);
        ensure_equals("level 1", bmp->calcDataSize(1), 2 * 1 * 3);

        LLPointer<LLImageRaw> five = new LLImageRaw(2, 2, 5);
        memset(five->getData(), 128, five->getDataSize());
        LLPointer<LLImageBMP> refused = new LLImageBMP();
        ensure("five channels refused", !refused->encode(five, 0.f));
    }
}
