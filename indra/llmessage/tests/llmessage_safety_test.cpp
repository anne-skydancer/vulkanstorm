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
        // the terminator is one more (empty) line: it reads as zero
        ensure("empty last line", dp.unpackS32(value, "v"));
        ensure_equals("empty last line is zero", value, 0);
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
}
