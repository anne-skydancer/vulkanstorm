/**
 * @file llmessage_safety_test.cpp
 * @brief Tests for the bugs fixed in llmessage cleanup, part 1 (see
 *        doc/clean/llmessage-findings.md for the test numbers).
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

// Every buffer that stands for received data is its own heap allocation of exactly the size
// received, so that the sanitizer build (AddressSanitizer) reports a read past its end.

#include "linden_common.h"

#include "lldatapacker.h"
#include "llhost.h"
#include "llmessagetemplate.h"
#include "lltemplatemessagereader.h"
#include "lltransfermanager.h"
#include "llxfer_vfile.h"
#include "lldir.h"
#include "v4coloru.h"
#include "message.h"

#include "../test/lltut.h"

#include <string>
#include <vector>

namespace
{
    // A transfer target that only keeps what addDelayedPacket() is given.
    class TestTransferTarget : public LLTransferTarget
    {
    public:
        TestTransferTarget() : LLTransferTarget(LLTTT_VFILE, LLUUID::null, LLTST_ASSET) {}

        using LLTransferTarget::addDelayedPacket;
        size_t delayedCount() const { return mDelayedPacketMap.size(); }

    protected:
        bool unpackParams(LLDataPacker&) override { return true; }
        void applyParams(const LLTransferTargetParams&) override {}
        LLTSCode dataCallback(const S32, U8*, const S32) override { return LLTS_OK; }
        void completionCallback(const LLTSCode) override {}
    };

    // One high frequency message, "SafetyTest" (number 5): a block with a variable field whose
    // length is 2 bytes ("Payload") and a fixed field of 4 bytes ("Tail").
    struct TestMessage
    {
        LLMessageTemplate* mTemplate;
        LLTemplateMessageReader::message_template_number_map_t mNumbers;
        char* mBlock;
        char* mPayload;
        char* mTail;

        TestMessage()
        {
            LLMessageStringTable* names = LLMessageStringTable::getInstance();
            mBlock = names->getString("SafetyBlock");
            mPayload = names->getString("Payload");
            mTail = names->getString("Tail");

            mTemplate = new LLMessageTemplate("SafetyTest", 5, MFT_HIGH);
            LLMessageBlock* block = new LLMessageBlock("SafetyBlock", MBT_SINGLE);
            block->addVariable(mPayload, MVT_VARIABLE, 2);
            block->addVariable(mTail, MVT_FIXED, 4);
            mTemplate->addBlock(block);
            mNumbers[5] = mTemplate;
        }

        ~TestMessage() { delete mTemplate; }

        // flags, packet id, extra header bytes (0), message number, then the body
        static std::vector<U8> packet(const std::vector<U8>& body)
        {
            std::vector<U8> pkt = { 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 5 };
            pkt.insert(pkt.end(), body.begin(), body.end());
            return pkt;
        }
    };
}

namespace tut
{
    struct llmessage_safety_data
    {
    };
    typedef test_group<llmessage_safety_data> llmessage_safety_test_t;
    typedef llmessage_safety_test_t::object llmessage_safety_object_t;
    tut::llmessage_safety_test_t tut_llmessage_safety("llmessage_safety");

    // --- LLTemplateMessageReader ---------------------------------------------------------------

    // A variable field that says it is longer than the packet is cut to nothing: it used to be
    // copied from past the end of the receive buffer.
    template<> template<>
    void llmessage_safety_object_t::test<1>()
    {
        TestMessage msg;
        std::vector<U8> pkt = TestMessage::packet({ 0x88, 0x13, 'a', 'b', 'c' }); // claims 5000 bytes
        LLHost host;

        LLTemplateMessageReader reader(msg.mNumbers);
        ensure("template found", reader.validateMessage(pkt.data(), (S32)pkt.size(), host, false));
        ensure("message read", reader.readMessage(pkt.data(), host));
        ensure_equals("the field is empty", reader.getSize(msg.mBlock, msg.mPayload), 0);

        // the fixed field after it is past the end as well: zeros
        U32 tail = 1;
        reader.getU32(msg.mBlock, msg.mTail, tail);
        ensure_equals("the missing fixed field is zero", tail, 0u);
    }

    // The same message with a length that fits is read whole; the fixed field is read into a
    // destination that is not aligned.
    template<> template<>
    void llmessage_safety_object_t::test<2>()
    {
        TestMessage msg;
        std::vector<U8> pkt = TestMessage::packet({ 0x03, 0x00, 'a', 'b', 'c', 1, 2, 3, 4 });
        LLHost host;

        LLTemplateMessageReader reader(msg.mNumbers);
        ensure("template found", reader.validateMessage(pkt.data(), (S32)pkt.size(), host, false));
        ensure("message read", reader.readMessage(pkt.data(), host));
        ensure_equals("payload size", reader.getSize(msg.mBlock, msg.mPayload), 3);

        char payload[3] = {};
        reader.getBinaryData(msg.mBlock, msg.mPayload, payload, 3);
        ensure("payload", memcmp(payload, "abc", 3) == 0);

        char raw[8] = {};
        reader.getBinaryData(msg.mBlock, msg.mTail, raw + 1, 4);
        const char expected[4] = { 1, 2, 3, 4 };
        ensure("tail read into a misaligned buffer", memcmp(raw + 1, expected, 4) == 0);
    }

    // A packet that ends inside the header has no message number to read.
    template<> template<>
    void llmessage_safety_object_t::test<3>()
    {
        TestMessage msg;
        LLHost host;
        for (S32 size = 1; size < (S32)LL_MINIMUM_VALID_PACKET_SIZE; ++size)
        {
            std::vector<U8> pkt(size, 0);
            LLTemplateMessageReader reader(msg.mNumbers);
            ensure("a packet shorter than the header is refused",
                   !reader.validateMessage(pkt.data(), size, host, false));
        }
    }

    // --- LLDataPackerBinaryBuffer ----------------------------------------------------------------

    // unpackString needs its terminator inside the buffer.
    template<> template<>
    void llmessage_safety_object_t::test<4>()
    {
        std::vector<U8> unterminated = { 'a', 'b', 'c', 'd' };
        LLDataPackerBinaryBuffer dp(unterminated.data(), (S32)unterminated.size());
        std::string value = "unchanged";
        ensure("an unterminated string is refused", !dp.unpackString(value, "s"));
        ensure_equals("nothing was read", value, std::string("unchanged"));

        std::vector<U8> terminated = { 'a', 'b', 'c', 0 };
        LLDataPackerBinaryBuffer dp2(terminated.data(), (S32)terminated.size());
        ensure("a terminated string is read", dp2.unpackString(value, "s"));
        ensure_equals("value", value, std::string("abc"));
        ensure("nothing left", !dp2.unpackString(value, "s"));
    }

    // A negative size is not "room enough".
    template<> template<>
    void llmessage_safety_object_t::test<5>()
    {
        std::vector<U8> data(8, 0);
        LLDataPackerBinaryBuffer dp(data.data(), (S32)data.size());
        U8 out[8] = {};
        ensure("negative size", !dp.unpackBinaryDataFixed(out, -1, "b"));
        ensure("negative size, large", !dp.unpackBinaryDataFixed(out, S32_MIN, "b"));
        ensure("a size that fits", dp.unpackBinaryDataFixed(out, 8, "b"));
    }

    // --- LLDataPackerAsciiBuffer -----------------------------------------------------------------

    static std::vector<char> ascii_text(const std::string& text)
    {
        std::vector<char> buffer(text.begin(), text.end());
        buffer.push_back('\0');
        return buffer;
    }

    // Fills the stack below the caller with a pattern, so that a local that is read before it is
    // set holds the pattern (and not the zeros a fresh stack page happens to hold).
#if defined(_MSC_VER)
    __declspec(noinline)
#else
    __attribute__((noinline))
#endif
    static void poison_stack()
    {
        volatile unsigned char pattern[8192];
        for (size_t i = 0; i < sizeof(pattern); ++i)
        {
            pattern[i] = 0x5a;
        }
    }

    // Binary data in the text: a count that is more than the line holds fails; a good line reads.
    template<> template<>
    void llmessage_safety_object_t::test<6>()
    {
        std::vector<char> good = ascii_text("0000000003 01 02 ff \n");
        LLDataPackerAsciiBuffer dp(good.data(), (S32)good.size());
        U8 out[8] = {};
        S32 out_size = 0;
        ensure("good line", dp.unpackBinaryData(out, (S32)sizeof(out), out_size, "d"));
        ensure_equals("size", out_size, 3);
        ensure("bytes", out[0] == 0x01 && out[1] == 0x02 && out[2] == 0xff);

        std::vector<char> lying = ascii_text("0000000100 01 02 \n");
        LLDataPackerAsciiBuffer dp2(lying.data(), (S32)lying.size());
        U8 big[200] = {};
        ensure("a count past the end of the line is refused",
               !dp2.unpackBinaryData(big, (S32)sizeof(big), out_size, "d"));
        ensure_equals("no size is reported", out_size, 0);

        std::vector<char> shortfixed = ascii_text("01 02 \n");
        LLDataPackerAsciiBuffer dp3(shortfixed.data(), (S32)shortfixed.size());
        ensure("fixed data shorter than asked is refused", !dp3.unpackBinaryDataFixed(out, 5, "d"));
        LLDataPackerAsciiBuffer dp4(shortfixed.data(), (S32)shortfixed.size());
        ensure("fixed data that is there", dp4.unpackBinaryDataFixed(out, 2, "d"));
        ensure("fixed bytes", out[0] == 0x01 && out[1] == 0x02);

        std::vector<char> negative = ascii_text("-000000001 01 \n");
        LLDataPackerAsciiBuffer dp5(negative.data(), (S32)negative.size());
        out_size = 99;
        ensure("a negative size is refused", !dp5.unpackBinaryData(out, (S32)sizeof(out), out_size, "d"));
        ensure_equals("no size is reported for it", out_size, 0);
    }

    // The cursor stops at the end of the text.
    template<> template<>
    void llmessage_safety_object_t::test<7>()
    {
        std::vector<char> text = ascii_text("5\n"); // 3 bytes with the terminator
        LLDataPackerAsciiBuffer dp(text.data(), (S32)text.size());
        S32 value = 0;
        ensure("first line", dp.unpackS32(value, "v"));
        ensure_equals("first value", value, 5);
        // the text is used up: the terminator is not a line
        ensure("terminator is not a line", !dp.unpackS32(value, "v"));
        ensure("no more text", !dp.unpackS32(value, "v"));
        ensure("and again", !dp.unpackS32(value, "v"));
    }

    // A number that is not one is zero, not what the stack held.
    template<> template<>
    void llmessage_safety_object_t::test<8>()
    {
        std::vector<char> text = ascii_text("nonsense\nnonsense\nnonsense\n   \n");
        LLDataPackerAsciiBuffer dp(text.data(), (S32)text.size());
        U8 u8 = 99;
        poison_stack();
        ensure("u8 line", dp.unpackU8(u8, "v"));
        ensure_equals("u8 not a number", (S32)u8, 0);

        LLColor4U color(1, 2, 3, 4);
        poison_stack();
        ensure("color line", dp.unpackColor4U(color, "v"));
        ensure("color not numbers", color.mV[0] == 0 && color.mV[1] == 0 && color.mV[2] == 0 && color.mV[3] == 0);

        // a blank line is the null UUID (the text it was read from was not set)
        LLUUID id;
        id.generate();
        poison_stack();
        ensure("uuid line", dp.unpackUUID(id, "v"));
        ensure("a blank uuid line is the null id", id.isNull());
    }

    // --- LLTransferTarget ------------------------------------------------------------------------

    // A delayed packet that arrives twice replaces the first one (the first leaked: the leak
    // sanitizer reports it when this test is built with it) and does not need room of its own.
    template<> template<>
    void llmessage_safety_object_t::test<9>()
    {
        TestTransferTarget target;
        U8 data[16] = { 1, 2, 3 };

        ensure("first", target.addDelayedPacket(7, LLTS_OK, data, 16));
        ensure("the same packet again", target.addDelayedPacket(7, LLTS_OK, data, 8));
        ensure_equals("one packet is kept", target.delayedCount(), (size_t)1);

        // fill to the limit: 101 packets are accepted, the 102nd is not
        for (S32 id = 100; id < 200; ++id)
        {
            ensure("room for another", target.addDelayedPacket(id, LLTS_OK, data, 4));
        }
        ensure_equals("101 packets", target.delayedCount(), (size_t)101);
        ensure("no room for a new one", !target.addDelayedPacket(500, LLTS_OK, data, 4));
        ensure("a packet that is there is replaced", target.addDelayedPacket(7, LLTS_OK, data, 4));
        ensure_equals("still 101 packets", target.delayedCount(), (size_t)101);
    }

    // --- LLXfer_VFile ----------------------------------------------------------------------------

    // The last part of a download that cannot be written (here the cache directory is not there)
    // ends the xfer with an error: the temp asset is not renamed into place and the callback does
    // not get a success.
    struct TestVFile : public LLXfer_VFile
    {
        TestVFile() : LLXfer_VFile(LLUUID::null, LLAssetType::AT_TEXTURE)
        {
            mBuffer = new char[4];
            memset(mBuffer, 1, 4);
            mBufferLength = 4;
        }
        S32 result() const { return mCallbackResult; }
        U32 getBufferLength() const { return mBufferLength; }
        void setBufferForTest(U32 length) { mBufferLength = length; }
    };

    // An LLDir with the delimiter set and no files: the cache path of a file is then "/<hex>/..."
    // from the root, which is not there.
    struct TestDir : public LLDir
    {
        TestDir() { mDirDelimiter = "/"; }
        void initAppDirs(const std::string&, const std::string&) override {}
        U32 countFilesInDir(const std::string&, const std::string&) override { return 0; }
        bool getNextFileInDir(const std::string&, const std::string&, std::string&) override { return false; }
        std::string getCurPath() override { return ""; }
        bool fileExists(const std::string&) const override { return false; }
        std::string getLLPluginLauncher() override { return ""; }
        std::string getLLPluginFilename(std::string) override { return ""; }
    };

    template<> template<>
    void llmessage_safety_object_t::test<10>()
    {
        TestDir dir;
        LLDir* saved = gDirUtilp;
        gDirUtilp = &dir;
        {
            TestVFile xfer;
            ensure("flush reports the failed write", xfer.flush() != 0);
            ensure_equals("the buffer is dropped", xfer.getBufferLength(), 0u);

            xfer.setBufferForTest(4);
            xfer.processEOF();
            ensure("the transfer does not end as a success", xfer.result() != 0);
        }
        gDirUtilp = saved;
    }

    // --- LLDataPackerAsciiBuffer::getValueStr -----------------------------------------------------

    // The text ends at its NUL, even when the buffer is larger: the reader does not step over the
    // NUL and go on into whatever follows.
    template<> template<>
    void llmessage_safety_object_t::test<11>()
    {
        char buf[64];
        memset(buf, 'X', sizeof(buf));
        memcpy(buf, "7\n", 3);  // "7\n", the NUL, then 'X' filler up to the end of the buffer

        LLDataPackerAsciiBuffer dp(buf, (S32)sizeof(buf));
        S32 first = 0;
        S32 second = -1;
        ensure("the first value is read", dp.unpackS32(first, "a"));
        ensure_equals("the first value", first, 7);
        ensure("nothing is read past the NUL", !dp.unpackS32(second, "b"));
        ensure_equals("the value is left alone", second, -1);
        ensure("and the next try fails as well", !dp.unpackS32(second, "b"));

        // the same with the names on
        char named[64];
        memset(named, 'X', sizeof(named));
        memcpy(named, "a\t7\n", 5);
        LLDataPackerAsciiBuffer dpn(named, (S32)sizeof(named));
        dpn.setIncludeNames(true);
        ensure("a named value is read", dpn.unpackS32(first, "a"));
        ensure("nothing is read past the NUL (names)", !dpn.unpackS32(second, "b"));
    }

    // A buffer with no NUL at all: the reader stops at the end of the buffer (the test is
    // meant to be run under the address sanitizer, which reports a read past it).
    template<> template<>
    void llmessage_safety_object_t::test<12>()
    {
        std::vector<char> heap(4, '5');  // "5555", no newline, no NUL, exactly as large as the buffer
        LLDataPackerAsciiBuffer dp(heap.data(), (S32)heap.size());
        S32 value = 0;
        ensure("the last line is read to the end of the buffer", dp.unpackS32(value, "a"));
        ensure_equals("the value", value, 5555);
        ensure("the buffer is used up", !dp.unpackS32(value, "b"));

        std::vector<char> lines(5, '1');  // "11\n11": the second line ends with the buffer
        lines[2] = '\n';
        LLDataPackerAsciiBuffer dp2(lines.data(), (S32)lines.size());
        S32 a = 0, b = 0, c = -1;
        ensure("first line", dp2.unpackS32(a, "a"));
        ensure("second line, cut by the end of the buffer", dp2.unpackS32(b, "b"));
        ensure_equals("first", a, 11);
        ensure_equals("second", b, 11);
        ensure("nothing after", !dp2.unpackS32(c, "c"));

        // an empty buffer and a packer without a buffer have nothing to read
        LLDataPackerAsciiBuffer empty(heap.data(), 0);
        ensure("an empty buffer", !empty.unpackS32(value, "a"));
        LLDataPackerAsciiBuffer none;
        ensure("no buffer", !none.unpackS32(value, "a"));
    }

    // A line of 512 bytes or more is cut to 511 characters, and the next field still reads
    // correctly: the reader goes to the real end of the line.
    template<> template<>
    void llmessage_safety_object_t::test<13>()
    {
        for (int names = 0; names < 2; ++names)
        {
            for (size_t len : { 511u, 512u, 513u, 600u, 2000u })
            {
                std::string text;
                if (names) text += "s\t";
                text += std::string(len, 'x');
                text += "\n";
                if (names) text += "n\t";
                text += "42\n";

                std::vector<char> buf(text.begin(), text.end());
                buf.push_back('\0');
                LLDataPackerAsciiBuffer dp(buf.data(), (S32)buf.size());
                dp.setIncludeNames(names != 0);

                std::string str;
                S32 number = 0;
                ensure("the long line is read", dp.unpackString(str, "s"));
                const size_t expected_len = names ? 509 : 511;
                ensure_equals("cut to 511 characters", str.size(), expected_len);
                ensure("and the content is kept", str == std::string(expected_len, 'x'));
                ensure("the field after it is read", dp.unpackS32(number, "n"));
                ensure_equals("and has the right value", number, 42);
            }
        }
    }

    // Text written by the packer reads back to the same values, with and without names, and a
    // missing or misnamed field fails the way it always did.
    template<> template<>
    void llmessage_safety_object_t::test<14>()
    {
        for (int names = 0; names < 2; ++names)
        {
            char buf[1024];
            memset(buf, 0, sizeof(buf));
            LLDataPackerAsciiBuffer out(buf, (S32)sizeof(buf));
            out.setIncludeNames(names != 0);

            const std::string str_in = "hello world  with spaces";
            const std::string empty_in;
            const std::string tabs_in = "a\tb";
            LLVector3 v3_in(1.5f, -2.25f, 3.f);
            LLUUID id_in;
            id_in.generate();
            ensure("pack s32", out.packS32(-123456, "i"));
            ensure("pack u32", out.packU32(4000000000u, "u"));
            ensure("pack f32", out.packF32(0.5f, "f"));
            ensure("pack string", out.packString(str_in, "s"));
            ensure("pack empty string", out.packString(empty_in, "e"));
            ensure("pack tabs", out.packString(tabs_in, "t"));
            ensure("pack vector3", out.packVector3(v3_in, "v"));
            ensure("pack uuid", out.packUUID(id_in, "id"));
            ensure("pack u8", out.packU8(200, "b"));

            LLDataPackerAsciiBuffer in(buf, (S32)sizeof(buf));
            in.setIncludeNames(names != 0);
            S32 i = 0; U32 u = 0; F32 f = 0; std::string s, e = "x", t; LLVector3 v; LLUUID id; U8 b = 0;
            ensure("unpack s32", in.unpackS32(i, "i"));
            ensure_equals("s32", i, -123456);
            ensure("unpack u32", in.unpackU32(u, "u"));
            ensure_equals("u32", u, 4000000000u);
            ensure("unpack f32", in.unpackF32(f, "f"));
            ensure_equals("f32", f, 0.5f);
            ensure("unpack string", in.unpackString(s, "s"));
            ensure_equals("string", s, str_in);
            ensure("unpack empty string", in.unpackString(e, "e"));
            ensure_equals("empty string", e, empty_in);
            ensure("unpack tabs", in.unpackString(t, "t"));
            ensure_equals("tabs", t, names ? std::string("a\tb") : tabs_in);
            ensure("unpack vector3", in.unpackVector3(v, "v"));
            ensure("vector3", v == v3_in);
            ensure("unpack uuid", in.unpackUUID(id, "id"));
            ensure("uuid", id == id_in);
            ensure("unpack u8", in.unpackU8(b, "b"));
            ensure_equals("u8", (S32)b, 200);
            ensure("the text is used up", !in.unpackS32(i, "more"));

            if (names)
            {
                // a field with another name than expected fails, and uses up its line
                LLDataPackerAsciiBuffer wrong(buf, (S32)sizeof(buf));
                wrong.setIncludeNames(true);
                ensure("wrong name fails", !wrong.unpackS32(i, "other"));
                ensure("the next field is read", wrong.unpackU32(u, "u"));
                ensure_equals("with its value", u, 4000000000u);
            }
        }
    }

    // An empty string as the last field before the NUL, a CRLF line that keeps its '\r', and a
    // NUL in the middle of the text that ends it.
    template<> template<>
    void llmessage_safety_object_t::test<15>()
    {
        for (int names = 0; names < 2; ++names)
        {
            // empty last field
            const char text[] = "x\t1\ne\t\n";
            const char textNoNames[] = "1\n\n";
            const char* src = names ? text : textNoNames;
            std::vector<char> buf(src, src + strlen(src) + 1);
            LLDataPackerAsciiBuffer dp(buf.data(), (S32)buf.size());
            dp.setIncludeNames(names != 0);
            S32 n = 0;
            std::string e = "unset";
            ensure("the first field", dp.unpackS32(n, "x"));
            ensure("an empty last field is read", dp.unpackString(e, "e"));
            ensure("and it is empty", e.empty());
            ensure("then the text ends", !dp.unpackString(e, "f"));

            // CRLF: the value keeps the '\r'
            const char crlf[] = "s\thello\r\nt\tworld\r\n";
            const char crlfNoNames[] = "hello\r\nworld\r\n";
            src = names ? crlf : crlfNoNames;
            std::vector<char> buf2(src, src + strlen(src) + 1);
            LLDataPackerAsciiBuffer dp2(buf2.data(), (S32)buf2.size());
            dp2.setIncludeNames(names != 0);
            std::string a, b;
            ensure("crlf first", dp2.unpackString(a, "s"));
            ensure("crlf second", dp2.unpackString(b, "t"));
            ensure_equals("the \\r is kept", a, std::string("hello\r"));
            ensure_equals("the \\r is kept (second)", b, std::string("world\r"));

            // an embedded NUL ends the text
            const char nul[] = "s\t1\nt\t2\0u\t3\n";
            const char nulNoNames[] = "1\n2\0" "3\n";
            std::vector<char> buf3;
            if (names) buf3.assign(nul, nul + sizeof(nul)); else buf3.assign(nulNoNames, nulNoNames + sizeof(nulNoNames));
            LLDataPackerAsciiBuffer dp3(buf3.data(), (S32)buf3.size());
            dp3.setIncludeNames(names != 0);
            S32 x = 0, y = 0, z = -1;
            ensure("before the NUL", dp3.unpackS32(x, "s"));
            ensure("up to the NUL", dp3.unpackS32(y, "t"));
            ensure_equals("value", y, 2);
            ensure("not past the NUL", !dp3.unpackS32(z, "u"));
            ensure_equals("untouched", z, -1);
        }
    }
}
