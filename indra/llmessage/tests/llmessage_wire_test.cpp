/**
 * @file llmessage_wire_test.cpp
 * @brief The bytes of built messages (LLTemplateMessageBuilder), pinned for the
 *        LLMsgVarData ownership change of llmessage cleanup, PR A (see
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

// The expected bytes below were produced by the code as it was before LLMsgVarData owned its
// bytes in a std::vector (a bare pointer shared by copies and deleted by LLMsgBlkData). The
// message is built by the template builder, copied with copyFromMessageData(), and every
// variable is set twice (with a longer and with a shorter value) so that replacing data is
// covered; the packet must be the same byte for byte.

#include "linden_common.h"

#include "llmath.h"
#include "llmessagetemplate.h"
#include "lltemplatemessagebuilder.h"
#include "lltemplatemessagereader.h"
#include "llhost.h"
#include "llquaternion.h"
#include "v3math.h"
#include "v4math.h"
#include "v3dmath.h"
#include "message.h"

#include "../test/lltut.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
    // "WireTest", high frequency, number 7:
    //   WireFixed  (single)       fixed fields of every width
    //   WireVar    (variable)     a variable field of 1 and of 2 length bytes
    //   WireMulti  (multiple, 2)  one U16
    struct WireMessage
    {
        LLMessageTemplate* mTemplate;
        LLTemplateMessageBuilder::message_template_name_map_t mTemplates;

        char* mName;
        LLTemplateMessageReader::message_template_number_map_t mNumbers;
        char* mWireFixed;
        char* mWireVar;
        char* mWireMulti;
        char* mU8;
        char* mU16;
        char* mU32;
        char* mS32;
        char* mF32;
        char* mU64;
        char* mVec3;
        char* mUUID;
        char* mBool;
        char* mIPAddr;
        char* mIPPort;
        char* mBin;
        char* mVar1;
        char* mVar2;
        char* mCount;

        WireMessage()
        {
            LLMessageStringTable* names = LLMessageStringTable::getInstance();
            mName = names->getString("WireTest");
            mWireFixed = names->getString("WireFixed");
            mWireVar = names->getString("WireVar");
            mWireMulti = names->getString("WireMulti");
            mU8 = names->getString("WU8");
            mU16 = names->getString("WU16");
            mU32 = names->getString("WU32");
            mS32 = names->getString("WS32");
            mF32 = names->getString("WF32");
            mU64 = names->getString("WU64");
            mVec3 = names->getString("WVec3");
            mUUID = names->getString("WUUID");
            mBool = names->getString("WBool");
            mIPAddr = names->getString("WIPAddr");
            mIPPort = names->getString("WIPPort");
            mBin = names->getString("WBin");
            mVar1 = names->getString("WVar1");
            mVar2 = names->getString("WVar2");
            mCount = names->getString("WCount");

            mTemplate = new LLMessageTemplate(mName, 7, MFT_HIGH);

            LLMessageBlock* fixed = new LLMessageBlock("WireFixed", MBT_SINGLE);
            fixed->addVariable(mU8, MVT_U8, 1);
            fixed->addVariable(mU16, MVT_U16, 2);
            fixed->addVariable(mU32, MVT_U32, 4);
            fixed->addVariable(mS32, MVT_S32, 4);
            fixed->addVariable(mF32, MVT_F32, 4);
            fixed->addVariable(mU64, MVT_U64, 8);
            fixed->addVariable(mVec3, MVT_LLVector3, 12);
            fixed->addVariable(mUUID, MVT_LLUUID, 16);
            fixed->addVariable(mBool, MVT_BOOL, 1);
            fixed->addVariable(mIPAddr, MVT_IP_ADDR, 4);
            fixed->addVariable(mIPPort, MVT_IP_PORT, 2);
            fixed->addVariable(mBin, MVT_FIXED, 5);
            mTemplate->addBlock(fixed);

            LLMessageBlock* var = new LLMessageBlock("WireVar", MBT_VARIABLE);
            var->addVariable(mVar1, MVT_VARIABLE, 1);
            var->addVariable(mVar2, MVT_VARIABLE, 2);
            mTemplate->addBlock(var);

            LLMessageBlock* multi = new LLMessageBlock("WireMulti", MBT_MULTIPLE, 2);
            multi->addVariable(mCount, MVT_U16, 2);
            mTemplate->addBlock(multi);

            mTemplates[mTemplate->mName] = mTemplate;
            mNumbers[7] = mTemplate;
        }

        ~WireMessage() { delete mTemplate; }

        void fill(LLTemplateMessageBuilder& b, bool twice) const
        {
            b.newMessage(mName);

            b.nextBlock(mWireFixed);
            if (twice)
            {
                // a first value that is replaced
                b.addU8(mU8, 0xEE);
                b.addU16(mU16, 0xEEEE);
                b.addU32(mU32, 0xEEEEEEEEu);
                b.addBinaryData(mBin, "zzzzz", 5);
            }
            b.addU8(mU8, 0xA5);
            b.addU16(mU16, 0xBEEF);
            b.addU32(mU32, 0xDEADBEEFu);
            b.addS32(mS32, -123456789);
            b.addF32(mF32, 1.5f);
            b.addU64(mU64, 0x0123456789ABCDEFull);
            b.addVector3(mVec3, LLVector3(1.f, -2.f, 0.25f));
            LLUUID id;
            id.set("01234567-89ab-cdef-0123-456789abcdef");
            b.addUUID(mUUID, id);
            b.addBOOL(mBool, true);
            b.addIPAddr(mIPAddr, 0x0100007Fu);
            b.addIPPort(mIPPort, 13000);
            b.addBinaryData(mBin, "\x01\x02\x03\x04\x05", 5);

            b.nextBlock(mWireVar);
            if (twice)
            {
                // a long value that a shorter one replaces
                b.addBinaryData(mVar1, "0123456789abcdef", 16);
            }
            b.addBinaryData(mVar1, "abc", 3);
            b.addString(mVar2, "hello, wire");
            b.nextBlock(mWireVar);
            b.addBinaryData(mVar1, "", 0);      // an empty variable field
            b.addBinaryData(mVar2, "\xFF\x00\x7F", 3);
            b.nextBlock(mWireVar);
            b.addString(mVar1, "");
            b.addString(mVar2, std::string(300, 'x'));

            b.nextBlock(mWireMulti);
            b.addU16(mCount, 11);
            b.nextBlock(mWireMulti);
            b.addU16(mCount, 22);
        }

        static std::string hex(const std::vector<U8>& v)
        {
            std::string s;
            char tmp[4];
            for (U8 c : v)
            {
                snprintf(tmp, sizeof(tmp), "%02x", c);
                s += tmp;
            }
            return s;
        }

        static std::vector<U8> build(LLTemplateMessageBuilder& b)
        {
            std::vector<U8> buf(MAX_BUFFER_SIZE, 0);
            const U32 n = b.buildMessage(buf.data(), (U32)buf.size(), 0);
            buf.resize(n);
            return buf;
        }
    };

    // The packet of the message above, from the code before the change.
    std::string repeat_hex(const char* byte, int n)
    {
        std::string s;
        for (int i = 0; i < n; ++i)
        {
            s += byte;
        }
        return s;
    }

    const std::string kExpectedHex =
        "00000000000007a5efbeefbeaddeeb32a4f80000c03fefcdab89674523010000803f000000c00000803e0123"
        "456789abcdef0123456789abcdef017f00000132c8010203040503036162630c0068656c6c6f2c2077697265"
        "00000300ff007f01002d01"
        + repeat_hex("78", 300) // the 300 x of the last string
        + "000b001600";
}

namespace tut
{
    struct llmessage_wire_data
    {
    };
    typedef test_group<llmessage_wire_data> llmessage_wire_test_t;
    typedef llmessage_wire_test_t::object llmessage_wire_object_t;
    tut::llmessage_wire_test_t tut_llmessage_wire("llmessage_wire");

    // The built packet has the bytes it had when the data was a shared bare pointer.
    template<> template<>
    void llmessage_wire_object_t::test<1>()
    {
        WireMessage msg;
        LLTemplateMessageBuilder builder(msg.mTemplates);
        msg.fill(builder, false);
        const std::vector<U8> bytes = WireMessage::build(builder);
        if (std::getenv("LL_WIRE_DUMP"))
        {
            printf("WIRE_HEX %s\n", WireMessage::hex(bytes).c_str());
        }
        ensure_equals("packet", WireMessage::hex(bytes), kExpectedHex);
    }

    // Values that replaced earlier values (and a long value replaced by a short one) give the
    // same packet as setting each once.
    template<> template<>
    void llmessage_wire_object_t::test<2>()
    {
        WireMessage msg;
        LLTemplateMessageBuilder builder(msg.mTemplates);
        msg.fill(builder, true);
        const std::vector<U8> bytes = WireMessage::build(builder);
        ensure_equals("packet", WireMessage::hex(bytes), kExpectedHex);
    }

    // copyFromMessageData() copies every variable; the copy builds the same packet, and it is
    // still the same after the message it was copied from is gone.
    template<> template<>
    void llmessage_wire_object_t::test<3>()
    {
        WireMessage msg;
        LLTemplateMessageBuilder copy(msg.mTemplates);
        {
            LLTemplateMessageBuilder original(msg.mTemplates);
            msg.fill(original, false);
            copy.newMessage(msg.mName);
            copy.copyFromMessageData(*original.getCurrentMessage());
            original.clearMessage();
        }
        const std::vector<U8> bytes = WireMessage::build(copy);
        ensure_equals("packet", WireMessage::hex(bytes), kExpectedHex);
    }

    // A variable that was never given data has no data and a size of -1; a copy of the variable
    // holds its own bytes.
    template<> template<>
    void llmessage_wire_object_t::test<4>()
    {
        LLMsgVarData empty;
        ensure("no data", empty.getData() == nullptr);
        ensure_equals("size", empty.getSize(), -1);

        const U8 src[3] = { 1, 2, 3 };
        LLMsgVarData a("x", MVT_FIXED);
        a.addData(src, 3, MVT_FIXED);
        ensure("has data", a.getData() != nullptr);

        LLMsgVarData b = a;
        ensure("a copy has its own bytes", b.getData() != a.getData());
        ensure("the same content", memcmp(a.getData(), b.getData(), 3) == 0);

        const U8 other[3] = { 9, 8, 7 };
        b.addData(other, 3, MVT_FIXED);
        ensure_equals("a is unchanged", ((const U8*)a.getData())[0], (U8)1);
        ensure_equals("b is replaced", ((const U8*)b.getData())[0], (U8)9);

        // a size of 0 leaves what is there
        a.addData(src, 0, MVT_FIXED);
        ensure_equals("size 0", a.getSize(), 0);
        ensure_equals("the old bytes stay", ((const U8*)a.getData())[2], (U8)3);
    }

    // The built packet decoded by the template reader gives every value back.
    template<> template<>
    void llmessage_wire_object_t::test<5>()
    {
        WireMessage msg;
        LLTemplateMessageBuilder builder(msg.mTemplates);
        msg.fill(builder, false);
        const std::vector<U8> pkt = WireMessage::build(builder);
        LLHost host;

        LLTemplateMessageReader reader(msg.mNumbers);
        ensure("validated", reader.validateMessage(pkt.data(), (S32)pkt.size(), host, false));
        ensure("read", reader.readMessage(pkt.data(), host));

        ensure_equals("fixed blocks", reader.getNumberOfBlocks(msg.mWireFixed), 1);
        ensure_equals("variable blocks", reader.getNumberOfBlocks(msg.mWireVar), 3);
        ensure_equals("multiple blocks", reader.getNumberOfBlocks(msg.mWireMulti), 2);

        U8 u8 = 0;
        reader.getU8(msg.mWireFixed, msg.mU8, u8);
        ensure_equals("u8", u8, (U8)0xA5);
        U16 u16 = 0;
        reader.getU16(msg.mWireFixed, msg.mU16, u16);
        ensure_equals("u16", u16, (U16)0xBEEF);
        U32 u32 = 0;
        reader.getU32(msg.mWireFixed, msg.mU32, u32);
        ensure_equals("u32", u32, 0xDEADBEEFu);
        S32 s32 = 0;
        reader.getS32(msg.mWireFixed, msg.mS32, s32);
        ensure_equals("s32", s32, -123456789);
        F32 f32 = 0.f;
        reader.getF32(msg.mWireFixed, msg.mF32, f32);
        ensure_equals("f32", f32, 1.5f);
        U64 u64 = 0;
        reader.getU64(msg.mWireFixed, msg.mU64, u64);
        ensure("u64", u64 == 0x0123456789ABCDEFull);
        LLVector3 v3;
        reader.getVector3(msg.mWireFixed, msg.mVec3, v3);
        ensure("vector3", v3.mV[0] == 1.f && v3.mV[1] == -2.f && v3.mV[2] == 0.25f);
        LLUUID id, expected;
        expected.set("01234567-89ab-cdef-0123-456789abcdef");
        reader.getUUID(msg.mWireFixed, msg.mUUID, id);
        ensure_equals("uuid", id, expected);
        bool b = false;
        reader.getBOOL(msg.mWireFixed, msg.mBool, b);
        ensure("bool", b);
        U32 ip = 0;
        reader.getIPAddr(msg.mWireFixed, msg.mIPAddr, ip);
        ensure_equals("ip", ip, 0x0100007Fu);
        U16 port = 0;
        reader.getIPPort(msg.mWireFixed, msg.mIPPort, port);
        ensure_equals("port", port, (U16)13000);
        U8 bin[5] = { 0 };
        reader.getBinaryData(msg.mWireFixed, msg.mBin, bin, 5);
        ensure("binary", memcmp(bin, "\x01\x02\x03\x04\x05", 5) == 0);

        // the variable fields, block by block
        ensure_equals("var1 size, block 0", reader.getSize(msg.mWireVar, 0, msg.mVar1), 3);
        ensure_equals("var1 size, block 1", reader.getSize(msg.mWireVar, 1, msg.mVar1), 0);
        ensure_equals("var1 size, block 2", reader.getSize(msg.mWireVar, 2, msg.mVar1), 1);
        ensure_equals("var2 size, block 1", reader.getSize(msg.mWireVar, 1, msg.mVar2), 3);
        ensure_equals("var2 size, block 2", reader.getSize(msg.mWireVar, 2, msg.mVar2), 301);
        char abc[3] = { 0 };
        reader.getBinaryData(msg.mWireVar, msg.mVar1, abc, 3, 0);
        ensure("var1, block 0", memcmp(abc, "abc", 3) == 0);
        std::string hello;
        reader.getString(msg.mWireVar, msg.mVar2, hello, 0);
        ensure_equals("var2, block 0", hello, std::string("hello, wire"));
        U8 odd[3] = { 0 };
        reader.getBinaryData(msg.mWireVar, msg.mVar2, odd, 3, 1);
        ensure("var2, block 1", odd[0] == 0xFF && odd[1] == 0x00 && odd[2] == 0x7F);
        std::string empty = "x";
        reader.getString(msg.mWireVar, msg.mVar1, empty, 2);
        ensure_equals("var1, block 2", empty, std::string());
        std::string longs;
        reader.getString(msg.mWireVar, msg.mVar2, longs, 2);
        ensure_equals("var2, block 2", longs, std::string(300, 'x'));

        U16 m0 = 0, m1 = 0;
        reader.getU16(msg.mWireMulti, msg.mCount, m0, 0);
        reader.getU16(msg.mWireMulti, msg.mCount, m1, 1);
        ensure_equals("multi 0", m0, (U16)11);
        ensure_equals("multi 1", m1, (U16)22);
    }

    // A variable that is added again loses its data: the bytes are freed (the leak checker
    // sees the old scheme drop them).
    template<> template<>
    void llmessage_wire_object_t::test<6>()
    {
        static char x[] = "x";
        LLMsgBlkData block("b", 0);
        const U8 src[4] = { 1, 2, 3, 4 };
        block.addVariable(x, MVT_FIXED);
        block.addData(x, src, 4, MVT_FIXED);
        ensure("data", block.mMemberVarData[x].getData() != nullptr);
        block.addVariable(x, MVT_FIXED);
        ensure("no data after the second addVariable", block.mMemberVarData[x].getData() == nullptr);
        ensure_equals("size", block.mMemberVarData[x].getSize(), -1);
    }
}
