/**
 * @file llpacker_golden_test.cpp
 * @brief The text the legacy packers write and read (LLDataPackerAsciiBuffer, LLNameValue),
 *        compared with golden files, for llmessage cleanup, PR A (see
 *        doc/clean/llmessage-findings.md, "PR A").
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Vulkanstorm Viewer Source Code
 * Copyright (C) 2026, Anne Skydancer
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, version 3 of the License or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See LICENSE and
 * NOTICE.md in the source tree.
 */

// The golden files in tests/golden were written by the packers as they were before the C
// string calls of lldatapacker.cpp and llnamevalue.cpp were replaced (sscanf return values
// kept, strcpy and strncpy as sized copies). The text is read by other viewers (animation
// and particle assets, name-value lists), so it must be the same byte for byte, and so must
// what the readers make of text that is not well formed.
//
// The two "count" sections of ascii_buffer_pack_limits.txt were re-recorded after the counting
// packer was fixed (it counted 1 for everything, and stepped a null pointer back), and again when
// its counts were made exact. The probe lines whose result depends on the C runtime (a negative
// number read as unsigned, an exponent out of range) were dropped from ascii_buffer_probe.txt.
//
// To write the golden files again (only to add a case, never to follow a code change), run
// the test with LL_PACKER_GOLDEN_WRITE=1 in the environment.

#include "linden_common.h"

#include "lldatapacker.h"
#include "llnamevalue.h"
#include "v2math.h"
#include "v3math.h"
#include "v4math.h"
#include "v4color.h"
#include "v4coloru.h"
#include "lluuid.h"

#include "../test/lltut.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#ifndef LL_PACKER_GOLDEN_DIR
#error LL_PACKER_GOLDEN_DIR must name the golden directory (see llmessage/CMakeLists.txt)
#endif

namespace
{
    // The first line where the text differs from the golden file, or "" when equal.
    std::string compare_golden(const char* file, const std::string& actual)
    {
        const std::string path = std::string(LL_PACKER_GOLDEN_DIR) + "/" + file;
        if (std::getenv("LL_PACKER_GOLDEN_WRITE"))
        {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << actual;
            return out.good() ? "" : "cannot write " + path;
        }

        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            return "cannot read " + path;
        }
        std::string expected((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        // a checkout with a CR LF conversion must not matter: the text has no CR of its own
        expected.erase(std::remove(expected.begin(), expected.end(), '\r'), expected.end());
        if (expected == actual)
        {
            return "";
        }

        std::istringstream e(expected), a(actual);
        std::string el, al;
        for (int line = 1;; ++line)
        {
            const bool eg = static_cast<bool>(std::getline(e, el));
            const bool ag = static_cast<bool>(std::getline(a, al));
            if (!eg && !ag)
            {
                return std::string(file) + ": differs, but not in a line";
            }
            if (eg != ag || el != al)
            {
                return std::string(file) + " line " + std::to_string(line) + ": expected [" + (eg ? el : "<end>")
                       + "] got [" + (ag ? al : "<end>") + "]";
            }
        }
    }

    std::string fmt(const char* f, ...)
    {
        char buf[1024];
        va_list ap;
        va_start(ap, f);
        vsnprintf(buf, sizeof(buf), f, ap);
        va_end(ap);
        return buf;
    }

    // The bits of a float: no printing of a decimal value that two C runtimes could write
    // differently.
    std::string bits(F32 v)
    {
        U32 u;
        memcpy(&u, &v, sizeof(u));
        return fmt("%08x", u);
    }

    // Text with the characters a diff would hide shown as \xHH.
    std::string visible(const char* p, size_t n)
    {
        std::string s;
        for (size_t i = 0; i < n; ++i)
        {
            const unsigned char c = (unsigned char)p[i];
            if (c == '\n')
            {
                s += "\\n\n";
            }
            else if (c >= 0x20 && c < 0x7f && c != '\\')
            {
                s += (char)c;
            }
            else
            {
                s += fmt("\\x%02x", c);
            }
        }
        return s;
    }

    const F32 kFloats[] = { 0.f, -0.f, 1.f, -1.5f, 1.f / 3.f, 1e-7f, 123456.789f, 3.0e10f, 1e30f, -2.5e-3f };
    const U8 kBytes[40] = { 0,   1,   2,   3,   4,   5,    6,    7,    8,    9,    10,   11,   12,
                            13,  14,  15,  16,  17,  127,  128,  129,  200,  254,  255,  0xde, 0xad,
                            0xbe, 0xef, 32,  33,  34,  35,   36,   37,   38,   39,   40,   41,   42 };
    const char* const kLongString =
        "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"
        "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"
        "0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789";

    // Every kind of field the packer writes, in one order. The result of each call is part of
    // the output: a buffer that runs out must say so in the same places.
    std::string pack_all(LLDataPacker& p)
    {
        std::string r;
        auto res = [&r](const char* what, bool ok) { r += fmt("%s=%d\n", what, ok ? 1 : 0); };

        res("string", p.packString("hello world", "str"));
        res("string-empty", p.packString("", "str_empty"));
        res("string-colon", p.packString("a: b\tc  d", "str_odd"));
        res("string-long", p.packString(kLongString, "str_long"));
        res("bin40", p.packBinaryData(kBytes, 40, "bin"));
        res("bin0", p.packBinaryData(kBytes, 0, "bin_empty"));
        res("bin-fixed", p.packBinaryDataFixed(kBytes + 22, 6, "bin_fixed"));
        res("u8", p.packU8(200, "u8"));
        res("u16", p.packU16(65535, "u16"));
        res("s16", p.packS16(-32768, "s16"));
        res("u32", p.packU32(4294967295u, "u32"));
        res("s32", p.packS32(-2147483647 - 1, "s32"));
        res("s32b", p.packS32(42, "s32b"));
        for (size_t i = 0; i < sizeof(kFloats) / sizeof(kFloats[0]); ++i)
        {
            res("f32", p.packF32(kFloats[i], "f32"));
        }
        res("color4", p.packColor4(LLColor4(0.25f, 0.5f, 0.75f, 1.f), "color4"));
        res("color4u", p.packColor4U(LLColor4U(255, 0, 128, 7), "color4u"));
        res("vec2", p.packVector2(LLVector2(1.5f, -2.25f), "vec2"));
        res("vec3", p.packVector3(LLVector3(1.f / 3.f, 1e-7f, -3.0e10f), "vec3"));
        res("vec4", p.packVector4(LLVector4(1.f, 2.f, 3.f, 4.5f), "vec4"));
        LLUUID id;
        id.set("01234567-89ab-cdef-0123-456789abcdef");
        res("uuid", p.packUUID(id, "uuid"));
        res("uuid-null", p.packUUID(LLUUID::null, "uuid_null"));
        return r;
    }

    // The same fields read back: what the reader makes of them.
    std::string unpack_all(LLDataPacker& p)
    {
        std::string r;
        auto res = [&r](const char* what, bool ok) { r += fmt("%s ok=%d", what, ok ? 1 : 0); };

        std::string s;
        res("string", p.unpackString(s, "str"));
        r += " [" + s + "]\n";
        res("string-empty", p.unpackString(s, "str_empty"));
        r += " [" + s + "]\n";
        res("string-colon", p.unpackString(s, "str_odd"));
        r += " [" + s + "]\n";
        res("string-long", p.unpackString(s, "str_long"));
        r += fmt(" len=%d [%s]\n", (int)s.size(), s.c_str());

        U8 buf[64];
        S32 out = -7;
        memset(buf, 0xcc, sizeof(buf));
        res("bin40", p.unpackBinaryData(buf, 64, out, "bin"));
        r += fmt(" size=%d\n", out);
        for (S32 i = 0; i < out && i < 64; ++i)
        {
            r += fmt("%02x", buf[i]);
        }
        r += "\n";
        out = -7;
        res("bin0", p.unpackBinaryData(buf, 64, out, "bin_empty"));
        r += fmt(" size=%d\n", out);
        memset(buf, 0xcc, sizeof(buf));
        res("bin-fixed", p.unpackBinaryDataFixed(buf, 6, "bin_fixed"));
        r += "\n";
        for (int i = 0; i < 8; ++i)
        {
            r += fmt("%02x", buf[i]);
        }
        r += "\n";

        U8 u8 = 0;
        res("u8", p.unpackU8(u8, "u8"));
        r += fmt(" %u\n", (unsigned)u8);
        U16 u16 = 0;
        res("u16", p.unpackU16(u16, "u16"));
        r += fmt(" %u\n", (unsigned)u16);
        S16 s16 = 0;
        res("s16", p.unpackS16(s16, "s16"));
        r += fmt(" %d\n", (int)s16);
        U32 u32 = 0;
        res("u32", p.unpackU32(u32, "u32"));
        r += fmt(" %u\n", (unsigned)u32);
        S32 s32 = 0;
        res("s32", p.unpackS32(s32, "s32"));
        r += fmt(" %d\n", (int)s32);
        res("s32b", p.unpackS32(s32, "s32b"));
        r += fmt(" %d\n", (int)s32);
        for (size_t i = 0; i < sizeof(kFloats) / sizeof(kFloats[0]); ++i)
        {
            F32 f = 99.f;
            res("f32", p.unpackF32(f, "f32"));
            r += " " + bits(f) + "\n";
        }
        LLColor4 c4;
        res("color4", p.unpackColor4(c4, "color4"));
        r += " " + bits(c4.mV[0]) + " " + bits(c4.mV[1]) + " " + bits(c4.mV[2]) + " " + bits(c4.mV[3]) + "\n";
        LLColor4U c4u;
        res("color4u", p.unpackColor4U(c4u, "color4u"));
        r += fmt(" %d %d %d %d\n", c4u.mV[0], c4u.mV[1], c4u.mV[2], c4u.mV[3]);
        LLVector2 v2;
        res("vec2", p.unpackVector2(v2, "vec2"));
        r += " " + bits(v2.mV[0]) + " " + bits(v2.mV[1]) + "\n";
        LLVector3 v3;
        res("vec3", p.unpackVector3(v3, "vec3"));
        r += " " + bits(v3.mV[0]) + " " + bits(v3.mV[1]) + " " + bits(v3.mV[2]) + "\n";
        LLVector4 v4;
        res("vec4", p.unpackVector4(v4, "vec4"));
        r += " " + bits(v4.mV[0]) + " " + bits(v4.mV[1]) + " " + bits(v4.mV[2]) + " " + bits(v4.mV[3]) + "\n";
        LLUUID id;
        res("uuid", p.unpackUUID(id, "uuid"));
        r += " " + id.asString() + "\n";
        res("uuid-null", p.unpackUUID(id, "uuid_null"));
        r += " " + id.asString() + "\n";
        return r;
    }

    std::string pack_text(bool names)
    {
        std::vector<char> buf(16384, 0);
        LLDataPackerAsciiBuffer p(buf.data(), (S32)buf.size());
        p.setIncludeNames(names);
        std::string r = pack_all(p);
        const size_t n = strlen(buf.data());
        r += fmt("size=%d text=%d\n", (int)p.getCurrentSize(), (int)n);
        r += "----\n" + visible(buf.data(), n) + "\n";
        return r;
    }

    // One field that the packer was given a buffer of this size for.
    std::string pack_text_small(S32 size, bool names)
    {
        std::vector<char> buf(size, 0);
        LLDataPackerAsciiBuffer p(buf.data(), size);
        p.setIncludeNames(names);
        std::string r = pack_all(p);
        r += fmt("size=%d buffer=%d\n", (int)p.getCurrentSize(), (int)p.getBufferSize());
        r += "----\n" + visible(buf.data(), buf.size()) + "\n";
        return r;
    }

    // What the packer writes when it only counts (no buffer).
    std::string pack_count(bool names)
    {
        LLDataPackerAsciiBuffer p;
        p.setIncludeNames(names);
        std::string r = pack_all(p);
        r += fmt("size=%d\n", (int)p.getCurrentSize());
        return r;
    }

    // What the reader makes of one line of text, field by field. The text is its own heap
    // allocation of exactly its size, so that a sanitizer sees a read past it.
    std::string probe_line(const std::string& text, bool names)
    {
        std::string r = "<<" + visible(text.data(), text.size()) + ">> names=" + (names ? "1" : "0") + "\n";
        auto run = [&](const char* what, auto&& fn) {
            std::vector<char> copy(text.begin(), text.end());
            copy.push_back('\0');
            std::unique_ptr<char[]> heap(new char[copy.size()]);
            memcpy(heap.get(), copy.data(), copy.size());
            LLDataPackerAsciiBuffer p(heap.get(), (S32)copy.size());
            p.setIncludeNames(names);
            r += fmt("  %-8s", what);
            r += fn(p);
            r += "\n";
        };

        run("u8", [](LLDataPackerAsciiBuffer& p) { U8 v = 77; bool ok = p.unpackU8(v, "k"); return fmt("ok=%d %u", ok, (unsigned)v); });
        run("u16", [](LLDataPackerAsciiBuffer& p) { U16 v = 77; bool ok = p.unpackU16(v, "k"); return fmt("ok=%d %u", ok, (unsigned)v); });
        run("s16", [](LLDataPackerAsciiBuffer& p) { S16 v = 77; bool ok = p.unpackS16(v, "k"); return fmt("ok=%d %d", ok, (int)v); });
        run("u32", [](LLDataPackerAsciiBuffer& p) { U32 v = 77; bool ok = p.unpackU32(v, "k"); return fmt("ok=%d %u", ok, (unsigned)v); });
        run("s32", [](LLDataPackerAsciiBuffer& p) { S32 v = 77; bool ok = p.unpackS32(v, "k"); return fmt("ok=%d %d", ok, (int)v); });
        run("f32", [](LLDataPackerAsciiBuffer& p) { F32 v = 77.f; bool ok = p.unpackF32(v, "k"); return fmt("ok=%d %s", ok, bits(v).c_str()); });
        run("vec2", [](LLDataPackerAsciiBuffer& p) {
            LLVector2 v(77.f, 78.f); bool ok = p.unpackVector2(v, "k");
            return fmt("ok=%d %s %s", ok, bits(v.mV[0]).c_str(), bits(v.mV[1]).c_str()); });
        run("vec3", [](LLDataPackerAsciiBuffer& p) {
            LLVector3 v(77.f, 78.f, 79.f); bool ok = p.unpackVector3(v, "k");
            return fmt("ok=%d %s %s %s", ok, bits(v.mV[0]).c_str(), bits(v.mV[1]).c_str(), bits(v.mV[2]).c_str()); });
        run("vec4", [](LLDataPackerAsciiBuffer& p) {
            LLVector4 v(77.f, 78.f, 79.f, 80.f); bool ok = p.unpackVector4(v, "k");
            return fmt("ok=%d %s %s %s %s", ok, bits(v.mV[0]).c_str(), bits(v.mV[1]).c_str(), bits(v.mV[2]).c_str(), bits(v.mV[3]).c_str()); });
        run("color4", [](LLDataPackerAsciiBuffer& p) {
            LLColor4 v(77.f, 78.f, 79.f, 80.f); bool ok = p.unpackColor4(v, "k");
            return fmt("ok=%d %s %s %s %s", ok, bits(v.mV[0]).c_str(), bits(v.mV[1]).c_str(), bits(v.mV[2]).c_str(), bits(v.mV[3]).c_str()); });
        run("color4u", [](LLDataPackerAsciiBuffer& p) {
            LLColor4U v(7, 8, 9, 10); bool ok = p.unpackColor4U(v, "k");
            return fmt("ok=%d %d %d %d %d", ok, v.mV[0], v.mV[1], v.mV[2], v.mV[3]); });
        run("uuid", [](LLDataPackerAsciiBuffer& p) {
            LLUUID v; v.set("ffffffff-ffff-ffff-ffff-ffffffffffff"); bool ok = p.unpackUUID(v, "k");
            return fmt("ok=%d %s", ok, v.asString().c_str()); });
        run("string", [](LLDataPackerAsciiBuffer& p) {
            std::string v = "unset"; bool ok = p.unpackString(v, "k");
            return fmt("ok=%d len=%d [%s]", ok, (int)v.size(), v.c_str()); });
        run("binary", [](LLDataPackerAsciiBuffer& p) {
            U8 b[16]; memset(b, 0xcc, sizeof(b)); S32 out = -7; bool ok = p.unpackBinaryData(b, 16, out, "k");
            std::string s = fmt("ok=%d size=%d ", ok, (int)out);
            for (int i = 0; i < 8; ++i) { s += fmt("%02x", b[i]); }
            return s; });
        run("fixed", [](LLDataPackerAsciiBuffer& p) {
            U8 b[16]; memset(b, 0xcc, sizeof(b)); bool ok = p.unpackBinaryDataFixed(b, 4, "k");
            std::string s = fmt("ok=%d ", ok);
            for (int i = 0; i < 8; ++i) { s += fmt("%02x", b[i]); }
            return s; });
        return r;
    }

    std::string probe_all()
    {
        // lines as a reader finds them: odd spacing, signs, text, long lines. No line is here
        // that the C runtimes read differently (a number that does not fit its type, a hex
        // number, an exponent with no digits): the golden files must be the same on every platform.
        const std::vector<std::string> plain = {
            "42", "  42", "\t42", "+42", "-0", "042", "42abc", "abc", "", " ", "255", "256", "65535",
            "65536", "2147483647",
            "1e3", "1.5", "3.14159265", "-2.5e-3", ".5", "5.", "1,5",
            "1.5 2.5", "1.5 2.5 3.5", "1.5 2.5 3.5 4.5", "  1.5   2.5   3.5   4.5  ", "1.5,2.5,3.5,4.5",
            "1 2 3 4", "255 0 128 7", "300 -5 abc 9", "1 2", "a b c d",
            "01234567-89ab-cdef-0123-456789abcdef", "  01234567-89ab-cdef-0123-456789abcdef  extra",
            "not-a-uuid", "01234567-89ab-cdef-0123-456789abcdef01234567-89ab-cdef-0123-456789abcdef",
            "hello world", "a: b\tc", "0000000004 de ad be ef", "0000000004 de ad be", "0000000002 zz yy",
            "0000000020 00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f 10 11 12 13", "-000000001", "0000000000",
            "0000000001 ff", "4 de ad be ef", "de ad be ef",
        };
        std::string r;
        for (const std::string& line : plain)
        {
            r += probe_line(line, false);
        }

        // with the names: the key, then the value; and one line longer than the reader keeps
        const std::vector<std::string> named = {
            "k 42", "k   42", "k\t42", "k", "x 42", "k 1.5 2.5 3.5 4.5", "k hello world", "k 0000000004 de ad be ef",
            "k 01234567-89ab-cdef-0123-456789abcdef", "k  a: b\tc",
            std::string("k ") + kLongString + kLongString, std::string(600, 'n') + " 1",
        };
        for (const std::string& line : named)
        {
            r += probe_line(line, true);
        }
        r += probe_line(std::string(kLongString) + kLongString, false);
        return r;
    }

    // One line per attribute of the name-value pairs the parser makes of the lines.
    std::string describe(const LLNameValue& nv)
    {
        std::string r = fmt("name=[%s] type=[%s] class=[%s] sendto=[%s] te=%d ce=%d se=%d data=%d viewer=%d",
                            nv.mName ? nv.mName : "(null)", nv.getType(), nv.getClass(), nv.getSendto(),
                            (int)nv.getTypeEnum(), (int)nv.getClassEnum(), (int)nv.getSendtoEnum(),
                            (int)nv.sendToData(), (int)nv.sendToViewer());
        if (nv.getTypeEnum() != NVT_NULL)
        {
            r += " print=[" + nv.printNameValue() + "] data=[" + nv.printData() + "]";
            std::ostringstream o;
            o << nv;
            r += " stream=[" + o.str() + "]";
        }
        return r + "\n";
    }

    std::string namevalue_text()
    {
        const std::vector<std::string> lines = {
            "Name STRING RW SV hello world",
            "  Name   STRING   RW   SV   spaced   out  ",
            "Foo F32 R S 1.5",
            "Foo F32 R S -2.25e-2",
            "bar S32 RW DSV -42",
            "bar S32 RW DSV 17abc",
            "v VEC3 RW SIM <1, 2, 3>",
            "v VEC3 RW S 1.5, 2.5, 3.5",
            "v VEC3 RW S <1, 2>",
            "v VEC3 RW S garbage",
            "v VEC3 RW S <1e30, 2e30, 3e30>",
            "a ASSET R DS asset-text",
            "u U32 RW S 123",
            "u64 U64 RW S 12345678901234",
            "x CAMERA RW S 1",
            "y UNKNOWN RW S 1",
            "noclass STRING hello",
            "noclass STRING S hello",
            "noclass STRING DS hello",
            "onlyname",
            "name type",
            "",
            "   ",
            "q STRING R DSV ",
            "q STRING RWX S not-a-class",
            "\tTabbed\tSTRING\tR\tS\ttab\tdata",
            "two\nlines STRING RW S one\nmore",
            std::string("long STRING RW S ") + std::string(2300, 'z'),
            std::string(2100, 'n') + " STRING RW S data",
        };
        std::string r;
        for (const std::string& line : lines)
        {
            r += "<<" + visible(line.data(), line.size()).substr(0, 80) + ">>\n";
            LLNameValue nv(line.c_str());
            r += "  " + describe(nv);
        }

        // the constructor with the parts
        {
            LLNameValue a("n1", "text here", "STRING", "RW", "S");
            r += "parts " + describe(a);
            LLNameValue b("n2", "9", "S32", "R", "DS");
            r += "parts " + describe(b);
            // (the three-part constructor leaves the value unset: printing it dereferences null,
            // see the findings document)
            LLNameValue c("n3", "F32", "RW");
            r += fmt("three name=[%s] type=[%s] class=[%s] sendto=[%s]\n", c.mName, c.getType(), c.getClass(), c.getSendto());

            // the setters and the assignment, for the string types
            LLNameValue s("s1", "first", "STRING", "RW", "S");
            s.setString("second");
            r += "set " + describe(s);
            s.setString(nullptr);
            r += "set-null " + describe(s);
            s.setString("third, longer than before");
            LLNameValue copy("s2", "x", "STRING", "RW", "S");
            copy = s;
            r += "assign " + describe(copy);
            LLNameValue as("as1", "asset one", "ASSET", "RW", "S");
            as.setAsset("asset two");
            r += "set-asset " + describe(as);
            as.setAsset(nullptr);
            r += "set-asset-null " + describe(as);
            LLNameValue as2("as2", "x", "ASSET", "RW", "S");
            as2 = as;
            r += "assign-asset " + describe(as2);
            LLNameValue ro("ro", "keep", "STRING", "R", "S");
            ro.setString("changed");
            r += "read-only " + describe(ro);
        }
        return r;
    }
}

namespace tut
{
    struct llpacker_golden_data
    {
    };
    typedef test_group<llpacker_golden_data> llpacker_golden_test_t;
    typedef llpacker_golden_test_t::object llpacker_golden_object_t;
    tut::llpacker_golden_test_t tut_llpacker_golden("llpacker_golden");

    // The text of every field type, with and without the names.
    template<> template<>
    void llpacker_golden_object_t::test<1>()
    {
        const std::string msg = compare_golden("ascii_buffer_pack_names.txt", pack_text(true));
        ensure(msg, msg.empty());
    }

    template<> template<>
    void llpacker_golden_object_t::test<2>()
    {
        const std::string msg = compare_golden("ascii_buffer_pack_plain.txt", pack_text(false));
        ensure(msg, msg.empty());
    }

    // The counting packer, and buffers that are too small: where the writing stops.
    template<> template<>
    void llpacker_golden_object_t::test<3>()
    {
        // the count is the size of the writing, exactly
        for (bool names : { true, false })
        {
            LLDataPackerAsciiBuffer count;
            count.setIncludeNames(names);
            pack_all(count);
            std::vector<char> buf(16384, 0);
            LLDataPackerAsciiBuffer write(buf.data(), (S32)buf.size());
            write.setIncludeNames(names);
            pack_all(write);
            ensure_equals(names ? "count equals write, names" : "count equals write, plain",
                          count.getCurrentSize(), write.getCurrentSize());
        }
        std::string text = "== count, names ==\n" + pack_count(true) + "== count, plain ==\n" + pack_count(false);
        for (S32 size : { 8, 16, 33, 100, 400 })
        {
            text += fmt("== buffer %d, names ==\n", (int)size) + pack_text_small(size, true);
            text += fmt("== buffer %d, plain ==\n", (int)size) + pack_text_small(size, false);
        }
        const std::string msg = compare_golden("ascii_buffer_pack_limits.txt", text);
        ensure(msg, msg.empty());
    }

    // The text read back gives the values written.
    template<> template<>
    void llpacker_golden_object_t::test<4>()
    {
        std::string text;
        for (bool names : { true, false })
        {
            std::vector<char> buf(16384, 0);
            LLDataPackerAsciiBuffer w(buf.data(), (S32)buf.size());
            w.setIncludeNames(names);
            pack_all(w);

            LLDataPackerAsciiBuffer rd(buf.data(), (S32)buf.size());
            rd.setIncludeNames(names);
            text += names ? "== names ==\n" : "== plain ==\n";
            text += unpack_all(rd);
        }
        const std::string msg = compare_golden("ascii_buffer_unpack.txt", text);
        ensure(msg, msg.empty());
    }

    // What the reader makes of lines that are not what the writer wrote.
    template<> template<>
    void llpacker_golden_object_t::test<5>()
    {
        const std::string msg = compare_golden("ascii_buffer_probe.txt", probe_all());
        ensure(msg, msg.empty());
    }

    // The name-value parser and printer.
    template<> template<>
    void llpacker_golden_object_t::test<6>()
    {
        const std::string msg = compare_golden("namevalue.txt", namevalue_text());
        ensure(msg, msg.empty());
    }

    // A name-value pair assigned to itself, or set from its own text, keeps its value (the text was
    // deleted before it was copied; AddressSanitizer reports the old order).
    template<> template<>
    void llpacker_golden_object_t::test<7>()
    {
        LLNameValue str("s", "some text", "STRING", "RW", "S");
        LLNameValue& alias = str;
        str = alias;
        ensure_equals("assigned to itself", std::string(str.getString()), std::string("some text"));
        str.setString(str.getString());
        ensure_equals("set from its own text", std::string(str.getString()), std::string("some text"));

        LLNameValue asset("a", "asset text", "ASSET", "RW", "S");
        LLNameValue& asset_alias = asset;
        asset = asset_alias;
        ensure_equals("asset assigned to itself", std::string(asset.getAsset()), std::string("asset text"));
        asset.setAsset(asset.getAsset());
        ensure_equals("asset set from its own text", std::string(asset.getAsset()), std::string("asset text"));
    }
}
