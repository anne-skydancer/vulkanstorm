// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
/**
 * @file   lluuid_test.cpp
 * @brief  LLUUID word helpers and HBXXH128 digests on a UUID at any address.
 *
 * LLUUID is a 16-byte array with no alignment of its own, so it often sits at
 * an odd offset inside a larger object. These tests put one there on purpose
 * and compare the results with values built byte by byte.
 */

#include "linden_common.h"

#include <cstring>
#include <sstream>
#include <string>

#include "../hbxxh.h"
#include "../lluuid.h"
// Compiled in place, as hbxxh.cpp does: the xxhash package is header-only.
#define XXH_INLINE_ALL
#include "xxhash/xxhash.h"

#include "../test/lltut.h"

namespace
{
    // One padding byte puts the UUID at offset 1: misaligned for U16, U32
    // and U64 access.
    struct alignas(8) OddUUID
    {
        U8 pad = 0;
        LLUUID id;
    };

    // The digest layout HBXXH128 documents: low word first, each word in
    // little-endian byte order (all our targets are little-endian).
    LLUUID expected_digest(const void* buffer, size_t len)
    {
        XXH128_hash_t hash = XXH3_128bits(buffer, len);
        LLUUID id;
        for (S32 i = 0; i < 8; ++i)
        {
            id.mData[i] = (U8)(hash.low64 >> (8 * i));
            id.mData[8 + i] = (U8)(hash.high64 >> (8 * i));
        }
        return id;
    }

    // Bytes 00 01 02 ... 0f.
    LLUUID counting_uuid()
    {
        LLUUID id;
        for (S32 i = 0; i < UUID_BYTES; ++i)
        {
            id.mData[i] = (U8)i;
        }
        return id;
    }
}

namespace tut
{
    struct lluuid_data
    {
    };
    typedef test_group<lluuid_data> lluuid_test;
    typedef lluuid_test::object lluuid_object;
    tut::lluuid_test lluuid_group("LLUUID");

    template<> template<>
    void lluuid_object::test<1>()
    {
        set_test_name("HBXXH128 one-shot digests into a UUID at an odd address");
        const std::string text("Vulkanstorm inventory item");
        const LLUUID expected = expected_digest(text.data(), text.size());

        ensure_equals("returned digest", HBXXH128::digest(text), expected);

        OddUUID odd;
        ensure("UUID sits at an odd address",
               (reinterpret_cast<uintptr_t>(&odd.id) & 1) == 1);
        HBXXH128::digest(odd.id, text);
        ensure_equals("std::string into odd UUID", odd.id, expected);

        odd.id.setNull();
        HBXXH128::digest(odd.id, text.c_str());
        ensure_equals("C string into odd UUID", odd.id, expected);

        odd.id.setNull();
        HBXXH128::digest(odd.id, (const void*)text.data(), text.size());
        ensure_equals("buffer into odd UUID", odd.id, expected);
        ensure_equals("padding byte untouched", (S32)odd.pad, 0);
    }

    template<> template<>
    void lluuid_object::test<2>()
    {
        set_test_name("HBXXH128 streaming digest matches the one-shot digest");
        const std::string text("streamed in two parts");
        const LLUUID expected = expected_digest(text.data(), text.size());

        HBXXH128 hasher;
        hasher.update(text.substr(0, 8));
        hasher.update(text.substr(8));

        OddUUID odd;
        hasher.digest(odd.id);
        ensure_equals("open digest into odd UUID", odd.id, expected);
        ensure_equals("open digest by reference", hasher.digest(), expected);

        hasher.finalize();
        ensure_equals("finalized digest", hasher.digest(), expected);
    }

    template<> template<>
    void lluuid_object::test<3>()
    {
        set_test_name("word helpers read a UUID at an odd address");
        OddUUID odd;
        odd.id = counting_uuid();

        // Words in little-endian order: 0x0706050403020100 ^ 0x0f0e0d0c0b0a0908.
        ensure_equals("getDigest64", odd.id.getDigest64(), (U64)0x0808080808080808ULL);

        // Shorts 0x0100, 0x0302, ... 0x0f0e: high bytes sum to 64, low bytes to 56.
        ensure_equals("getCRC16", (U32)odd.id.getCRC16(), (U32)(64 * 256 + 56));

        LLUUID mask;
        for (S32 i = 0; i < UUID_BYTES; ++i)
        {
            mask.mData[i] = 0xF0;
        }
        OddUUID mixed;
        mixed.id = odd.id;
        mixed.id ^= mask;
        for (S32 i = 0; i < UUID_BYTES; ++i)
        {
            ensure_equals("operator^= byte", (S32)mixed.id.mData[i], i ^ 0xF0);
        }
        ensure_equals("operator^", odd.id ^ mask, mixed.id);
    }

    template<> template<>
    void lluuid_object::test<4>()
    {
        set_test_name("operator>> fails on a short stream, reads malformed text as null");
        std::istringstream good("3c115e51-04f4-523c-9fa6-98aff1034730");
        LLUUID id;
        good >> id;
        ensure("good stream stays good", !good.fail());
        ensure_equals("parsed", id, LLUUID("3c115e51-04f4-523c-9fa6-98aff1034730"));

        std::istringstream shortStream("3c115e51-04f4");
        LLUUID shortId("3c115e51-04f4-523c-9fa6-98aff1034730");
        shortStream >> shortId;
        ensure("short stream fails", shortStream.fail());
        ensure("and reads as null", shortId.isNull());

        std::istringstream bad("zzzzzzzz-zzzz-zzzz-zzzz-zzzzzzzzzzzz");
        LLUUID badId("3c115e51-04f4-523c-9fa6-98aff1034730");
        bad >> badId;
        ensure("malformed text keeps the stream good", !bad.fail());
        ensure("malformed text reads as null", badId.isNull());
    }
}
