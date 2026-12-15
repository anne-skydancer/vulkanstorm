/**
 * @file llmessage_server_test.cpp
 * @brief Tests for llmessage cleanup, PR B (see doc/clean/llmessage-findings.md, "PR B"):
 *        the zero-code expansion in LLMessageSystem::checkMessages() and the RequestXfer
 *        requests a simulator can send (LLXferManager::processFileRequest()).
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

// The packets are queued on a real LLMessageSystem (its socket is bound to an OS assigned port and
// never read: the ring of buffered packets is read first) and read with checkMessages(), so the
// receive loop is the one the viewer runs. The message system reads a small template file that
// the fixture writes (the messages of the tests and the two the code under test names).

#include "linden_common.h"

#include "llapr.h"
#include "llassetstorage.h"
#include "llcircuit.h"
#include "llhost.h"
#include "llpacketbuffer.h"
#include "llxfermanager.h"
#include "message.h"

#include "../test/lltut.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace
{
    // ZcPing (high 1) and ZcLong (high 2): one block with a fixed field of 8 and of 600 bytes.
    // ZcTrap (high 0) is the message a packet of zeros would be: nothing may ever deliver it.
    // RequestXfer and AssetUploadComplete are as in message_template.msg.
    constexpr S32 LONG_SIZE = 600;

    const char* const TEMPLATE_BODY = R"(version 2.0
{
    ZcPing High 1 NotTrusted Unencoded
    {
        ZcBlock Single
        {   ZcData  Fixed 8 }
    }
}
{
    ZcLong High 2 NotTrusted Unencoded
    {
        ZcBlock Single
        {   ZcData  Fixed 600 }
    }
}
{
    ZcTrap High 0 NotTrusted Unencoded
    {
        ZcBlock Single
        {   ZcData  Fixed 1 }
    }
}
{
    RequestXfer Low 156 NotTrusted Zerocoded
    {
        XferID Single
        {   ID                  U64         }
        {   Filename            Variable 1  }
        {   FilePath            U8          }
        {   DeleteOnCompletion  BOOL        }
        {   UseBigPackets       BOOL        }
        {   VFileID             LLUUID      }
        {   VFileType           S16         }
    }
}
{
    AbortXfer Low 157 NotTrusted Unencoded
    {
        XferID Single
        {   ID      U64 }
        {   Result  S32 }
    }
}
{
    AssetUploadComplete Low 334 NotTrusted Unencoded
    {
        AssetBlock Single
        {   UUID    LLUUID  }
        {   Type    S8      }
        {   Success BOOL    }
    }
}
)";

    // The template file of a fixture, removed with it.
    class TemplateFile
    {
    public:
        TemplateFile()
        {
            LLUUID unique;
            unique.generate();
            mPath = (std::filesystem::temp_directory_path() / ("llmessage_server_test_" + unique.asString() + ".msg")).string();
            std::ofstream file(mPath, std::ios::binary);
            file << TEMPLATE_BODY;
        }
        ~TemplateFile()
        {
            std::error_code ignored;
            std::filesystem::remove(mPath, ignored);
        }
        TemplateFile(const TemplateFile&) = delete;
        TemplateFile& operator=(const TemplateFile&) = delete;

        const std::string& path() const { return mPath; }

    private:
        std::string mPath;
    };

    // A message system whose inbound ring a test can fill.
    class TestMessageSystem : public LLMessageSystem
    {
    public:
        explicit TestMessageSystem(const std::string& template_file)
            : LLMessageSystem(template_file, NET_USE_OS_ASSIGNED_PORT, 1, 0, 0, true, 5.f, 100.f)
        {
        }

        void queue(const LLHost& from, const std::vector<U8>& packet)
        {
            LLPacketBuffer buffer(from, reinterpret_cast<const char*>(packet.data()), static_cast<S32>(packet.size()));
            mHighPriorityInbound.pushPacket(buffer);
        }
    };

    // flags, packet id (4 bytes), extra header bytes (0), the high frequency message number, the body
    std::vector<U8> highPacket(U8 flags, U8 number, const std::vector<U8>& body, U8 id = 1)
    {
        std::vector<U8> packet = { flags, 0x00, 0x00, 0x00, id, 0x00, number };
        packet.insert(packet.end(), body.begin(), body.end());
        return packet;
    }

    // An asset storage that only keeps the queue of uploads (what storeAssetData() fills).
    class TestAssetStorage : public LLAssetStorage
    {
    public:
        explicit TestAssetStorage(LLMessageSystem* msg) : LLAssetStorage(msg, nullptr) {}

        void queueUpload(const LLUUID& id, LLAssetType::EType type)
        {
            auto* request = new LLAssetRequest(id, type);
            // not [this]: the callback of an upload still queued runs from ~LLAssetStorage(), when this
            // class is already gone; the counts live apart from the object
            std::shared_ptr<Counts> counts = mCounts;
            request->mUpCallback = [counts](const LLUUID&, void*, S32 status, LLExtStat)
            {
                counts->mStatus = status;
                ++counts->mCalls;
            };
            mPendingUploads.push_back(request);
        }
        void finishUpload(const LLUUID& id, LLAssetType::EType type, bool success)
        {
            _callUploadCallbacks(id, type, success, LLExtStat::NONE);
        }
        void abortAll() { _cleanupRequests(true, LL_ERR_CIRCUIT_GONE); }
        size_t numUploads() const { return mPendingUploads.size(); }

        struct Counts
        {
            S32 mStatus{0};
            S32 mCalls{0};
        };
        std::shared_ptr<Counts> mCounts{ std::make_shared<Counts>() };

        void storeAssetData(const LLTransactionID&, LLAssetType::EType, LLStoreAssetCallback, void*, bool, bool, bool, bool,
                            F64Seconds) override {}
        void storeAssetData(const std::string&, const LLTransactionID&, LLAssetType::EType, LLStoreAssetCallback, void*, bool,
                            bool, bool, F64Seconds) override {}
        void logAssetStorageInfo() override {}

    protected:
        void _queueDataRequest(const LLUUID&, LLAssetType::EType, LLGetAssetCallback, void*, bool, bool) override {}
    };

    // Makes a storage the global one for a test and puts the old one back, also when the test fails.
    class AssetStorageScope
    {
    public:
        explicit AssetStorageScope(LLAssetStorage* storage) : mSaved(gAssetStorage) { gAssetStorage = storage; }
        ~AssetStorageScope() { gAssetStorage = mSaved; }
        AssetStorageScope(const AssetStorageScope&) = delete;
        AssetStorageScope& operator=(const AssetStorageScope&) = delete;

    private:
        LLAssetStorage* mSaved;
    };

    // An xfer manager that counts the xfers a request made and then removed again: a refused request
    // makes none, an accepted one makes one (its send fails here: there is no cache file).
    class CountingXferManager : public LLXferManager
    {
    public:
        void removeXfer(LLXfer* xfer, xfer_list_t& list) override
        {
            ++mRemoved;
            LLXferManager::removeXfer(xfer, list);
        }
        bool validateVFileForUpload(const LLUUID& id, LLAssetType::EType type) override
        {
            ++mValidated;
            mLastResult = LLXferManager::validateVFileForUpload(id, type);
            return mLastResult;
        }
        S32 mRemoved{0};
        S32 mValidated{0};
        bool mLastResult{false};
    };

    S32 gExceptionCalls = 0;
    void countException(LLMessageSystem*, void*, EMessageException) { ++gExceptionCalls; }

    constexpr U8 ZERO_CODED = 0x80;

    // The body of "ZcPing": 7 zero bytes and a 9, zero-coded as 0 7 9 (a zero byte starts a token
    // and the byte after it is the number of zeros).
    std::vector<U8> zeroCodedPingBody() { return { 0x00, 0x07, 0x09 }; }
    std::vector<U8> plainPingBody() { return { 0, 0, 0, 0, 0, 0, 0, 9 }; }

    // A RequestXfer packet (low frequency number 156): XferID block with the id, the file name
    // (a variable field with 1 length byte), the path, two booleans, the VFileID and its type.
    std::vector<U8> requestXferPacket(U8 id, const std::string& filename, U8 path, const LLUUID& vfile_id, S16 vfile_type)
    {
        std::vector<U8> packet = { 0x00, 0x00, 0x00, 0x00, id, 0x00, 0xFF, 0xFF, 0x00, 0x9C };
        for (int i = 0; i < 8; ++i)
        {
            packet.push_back(static_cast<U8>(0x10 + i)); // the transfer id
        }
        packet.push_back(static_cast<U8>(filename.size()));
        packet.insert(packet.end(), filename.begin(), filename.end());
        packet.push_back(path);
        packet.push_back(0);                             // DeleteOnCompletion
        packet.push_back(0);                             // UseBigPackets
        packet.insert(packet.end(), vfile_id.mData, vfile_id.mData + UUID_BYTES);
        packet.push_back(static_cast<U8>(vfile_type & 0xFF));
        packet.push_back(static_cast<U8>((vfile_type >> 8) & 0xFF));
        return packet;
    }
}

namespace tut
{
    struct llmessage_server_data
    {
        TemplateFile mTemplateFile;
        std::unique_ptr<TestMessageSystem> mSystemOwner;   // gMessageSystem too, as the library expects
        TestMessageSystem& mSystem;
        LLHost mHost;
        char* mBlock;
        char* mData;

        llmessage_server_data()
            : mSystemOwner(std::make_unique<TestMessageSystem>(mTemplateFile.path()))
            , mSystem(*mSystemOwner)
            , mHost(0x7f000001, 4242)
        {
            static bool apr_ready = false;
            if (!apr_ready)
            {
                ll_init_apr();
                apr_ready = true;
            }

            LLMessageStringTable* names = LLMessageStringTable::getInstance();
            mBlock = names->getString("ZcBlock");
            mData = names->getString("ZcData");

            // the circuits (their destructors too) reach the message system through the global
            gMessageSystem = mSystemOwner.get();
            mSystem.enableCircuit(mHost, false);
        }

        ~llmessage_server_data()
        {
            mSystemOwner.reset();
            gMessageSystem = nullptr;
        }

        std::string messageName() { return mSystem.getMessageName(); }

        // The packets of the overflow tests: all stand for more than the receive buffer holds.
        // After the six header bytes and the message number the body is "filler" bytes that
        // stand for themselves, then the tail.
        static std::vector<U8> overflowPacket(size_t filler, const std::vector<U8>& tail, U8 id)
        {
            std::vector<U8> body(filler, 0x01);
            body.insert(body.end(), tail.begin(), tail.end());
            return highPacket(ZERO_CODED, 1, body, id);
        }

        bool dataIs(const std::vector<U8>& expected)
        {
            std::vector<U8> got(expected.size());
            mSystem.getBinaryDataFast(mBlock, mData, got.data(), static_cast<S32>(got.size()));
            return got == expected;
        }
    };
    typedef test_group<llmessage_server_data> llmessage_server_test_t;
    typedef llmessage_server_test_t::object llmessage_server_object_t;
    tut::llmessage_server_test_t tut_llmessage_server("llmessage_server");

    // --- zero-coded packets ----------------------------------------------------------------------

    // A zero-coded packet is expanded and read, and the expansion is the body it stands for.
    template<> template<>
    void llmessage_server_object_t::test<1>()
    {
        mSystem.queue(mHost, highPacket(ZERO_CODED, 1, zeroCodedPingBody()));

        LockMessageChecker checker(&mSystem);
        ensure("zero-coded packet is valid", mSystem.checkMessages(checker));
        ensure_equals("message", messageName(), std::string("ZcPing"));
        ensure("expanded body", dataIs(plainPingBody()));
        ensure("no packet is left", !mSystem.checkMessages(checker));
    }

    // A run of zeros longer than 255 is written by the encoder as several tokens (0 255 0 255 0 89).
    template<> template<>
    void llmessage_server_object_t::test<2>()
    {
        std::vector<U8> encoded = { 0x00, 0xFF, 0x00, 0xFF, 0x00, 0x59, 0x42 };   // 255 + 255 + 89 zeros, then 0x42
        mSystem.queue(mHost, highPacket(ZERO_CODED, 2, encoded));

        LockMessageChecker checker(&mSystem);
        ensure("long run is valid", mSystem.checkMessages(checker));
        ensure_equals("message", messageName(), std::string("ZcLong"));

        std::vector<U8> expected(LONG_SIZE, 0);
        expected.back() = 0x42;
        std::vector<U8> got(LONG_SIZE);
        mSystem.getBinaryDataFast(mBlock, mData, got.data(), LONG_SIZE);
        ensure("expanded body", got == expected);
    }

    // Packets that are zero-coded and packets that are not are read in the order they came.
    template<> template<>
    void llmessage_server_object_t::test<3>()
    {
        mSystem.queue(mHost, highPacket(ZERO_CODED, 1, zeroCodedPingBody(), 1));
        mSystem.queue(mHost, highPacket(0x00, 1, { 1, 2, 3, 4, 5, 6, 7, 8 }, 2));
        mSystem.queue(mHost, highPacket(ZERO_CODED, 1, zeroCodedPingBody(), 3));

        LockMessageChecker checker(&mSystem);
        ensure("first", mSystem.checkMessages(checker));
        ensure("first body", dataIs(plainPingBody()));
        ensure("second", mSystem.checkMessages(checker));
        ensure("second body", dataIs({ 1, 2, 3, 4, 5, 6, 7, 8 }));
        ensure("third", mSystem.checkMessages(checker));
        ensure("third body", dataIs(plainPingBody()));
        ensure("no packet is left", !mSystem.checkMessages(checker));
    }

    // --- RequestXfer: the file name branch -------------------------------------------------------

    // A file the viewer did not expect is refused: nothing is queued to send.
    template<> template<>
    void llmessage_server_object_t::test<4>()
    {
        LLXferManager xfer_manager;
        LockMessageChecker checker(&mSystem);

        // a name that was not announced with expectFileForTransfer(), with no path
        mSystem.queue(mHost, requestXferPacket(1, "not_announced.txt", LL_PATH_NONE, LLUUID::null, 0));
        ensure("request is valid", mSystem.checkMessages(checker));
        xfer_manager.processFileRequest(&mSystem, nullptr);
        ensure("unexpected file refused", xfer_manager.mSendList.empty());

        // a cache name that is not <letters, digits, _ or ->.tmp
        mSystem.queue(mHost, requestXferPacket(2, "../outside.tmp", LL_PATH_CACHE, LLUUID::null, 0));
        ensure("request is valid", mSystem.checkMessages(checker));
        xfer_manager.processFileRequest(&mSystem, nullptr);
        ensure("illegal cache name refused", xfer_manager.mSendList.empty());

        // any other directory
        mSystem.queue(mHost, requestXferPacket(3, "x.tmp", LL_PATH_USER_SETTINGS, LLUUID::null, 0));
        ensure("request is valid", mSystem.checkMessages(checker));
        xfer_manager.processFileRequest(&mSystem, nullptr);
        ensure("restricted directory refused", xfer_manager.mSendList.empty());
    }

    // An announced file is allowed once, and only once.
    template<> template<>
    void llmessage_server_object_t::test<5>()
    {
        LLXferManager xfer_manager;
        ensure("not announced", !xfer_manager.validateFileForTransfer("announced.txt"));
        xfer_manager.expectFileForTransfer("announced.txt");
        ensure("announced", xfer_manager.validateFileForTransfer("announced.txt"));
        ensure("used up", !xfer_manager.validateFileForTransfer("announced.txt"));
    }
    // --- a zero-coded packet whose expansion does not fit ----------------------------------------

    // 40 tokens of 255 zeros are 10200 bytes: more than the 8192 of the receive buffer. The
    // packet is dropped as a whole; what the buffer held at the point of the overflow is never
    // delivered as a message (it would be the all-zero "ZcTrap").
    template<> template<>
    void llmessage_server_object_t::test<6>()
    {
        std::vector<U8> tokens;
        for (int i = 0; i < 40; ++i)
        {
            tokens.push_back(0x00);
            tokens.push_back(0xFF);
        }
        mSystem.queue(mHost, highPacket(ZERO_CODED, 1, tokens, 1));

        LockMessageChecker checker(&mSystem);
        ensure("an oversize packet is not a message", !mSystem.checkMessages(checker));

        // the system goes on with what comes next
        mSystem.queue(mHost, highPacket(ZERO_CODED, 1, zeroCodedPingBody(), 2));
        ensure("the next packet is read", mSystem.checkMessages(checker));
        ensure_equals("message", messageName(), std::string("ZcPing"));
        ensure("body", dataIs(plainPingBody()));
    }

    // The valid packet queued behind an oversize one is read by the same call: the loop goes
    // on with the next packet (it used to end for the frame, or to deliver the garbage).
    template<> template<>
    void llmessage_server_object_t::test<7>()
    {
        std::vector<U8> tokens;
        for (int i = 0; i < 40; ++i)
        {
            tokens.push_back(0x00);
            tokens.push_back(0xFF);
        }
        mSystem.queue(mHost, highPacket(ZERO_CODED, 1, tokens, 1));
        mSystem.queue(mHost, highPacket(ZERO_CODED, 1, zeroCodedPingBody(), 2));

        LockMessageChecker checker(&mSystem);
        ensure("the valid packet is read", mSystem.checkMessages(checker));
        ensure_equals("message", messageName(), std::string("ZcPing"));
        ensure("body", dataIs(plainPingBody()));
        ensure("no packet is left", !mSystem.checkMessages(checker));
    }

    // The same for the other two places where the expansion can run out of room: a token of
    // zeros that starts near the end of the buffer (0 N), and the wrap token (0 0 N). Each is
    // followed by two valid packets, and both are read.
    template<> template<>
    void llmessage_server_object_t::test<8>()
    {
        gExceptionCalls = 0;
        mSystem.setExceptionFunc(MX_WROTE_PAST_BUFFER_SIZE, &countException);
        mSystem.queue(mHost, overflowPacket(8100, { 0x00, 0xFF }, 1));
        mSystem.queue(mHost, highPacket(ZERO_CODED, 1, zeroCodedPingBody(), 2));
        mSystem.queue(mHost, overflowPacket(8100, { 0x00, 0x00, 0x05 }, 3));
        mSystem.queue(mHost, highPacket(0x00, 1, { 1, 2, 3, 4, 5, 6, 7, 8 }, 4));

        LockMessageChecker checker(&mSystem);
        ensure("first valid packet", mSystem.checkMessages(checker));
        ensure_equals("message", messageName(), std::string("ZcPing"));
        ensure("first body", dataIs(plainPingBody()));
        ensure("second valid packet", mSystem.checkMessages(checker));
        ensure_equals("message", messageName(), std::string("ZcPing"));
        ensure("second body", dataIs({ 1, 2, 3, 4, 5, 6, 7, 8 }));
        ensure("no packet is left", !mSystem.checkMessages(checker));
        ensure_equals("an oversize packet calls no exception callback (no disconnect)", gExceptionCalls, 0);
    }

    // --- RequestXfer: the VFileID branch ---------------------------------------------------------

    // A VFileID is allowed while storeAssetData() holds an upload of that asset and type, and
    // not before, not for another id or type, and not after the upload is over.
    template<> template<>
    void llmessage_server_object_t::test<9>()
    {
        LLXferManager xfer_manager;
        LLUUID asset_id;
        asset_id.generate();
        LLUUID other_id;
        other_id.generate();

        ensure("no asset storage: refused", !xfer_manager.validateVFileForUpload(asset_id, LLAssetType::AT_NOTECARD));

        TestAssetStorage storage(&mSystem);
        AssetStorageScope scope(&storage);

        ensure("not queued: refused", !xfer_manager.validateVFileForUpload(asset_id, LLAssetType::AT_NOTECARD));

        storage.queueUpload(asset_id, LLAssetType::AT_NOTECARD);
        ensure("queued: allowed", xfer_manager.validateVFileForUpload(asset_id, LLAssetType::AT_NOTECARD));
        ensure("allowed for the whole upload", xfer_manager.validateVFileForUpload(asset_id, LLAssetType::AT_NOTECARD));
        ensure("another id: refused", !xfer_manager.validateVFileForUpload(other_id, LLAssetType::AT_NOTECARD));
        ensure("another type: refused", !xfer_manager.validateVFileForUpload(asset_id, LLAssetType::AT_GESTURE));
        ensure("the null id: refused", !xfer_manager.validateVFileForUpload(LLUUID::null, LLAssetType::AT_NOTECARD));

        storage.finishUpload(asset_id, LLAssetType::AT_NOTECARD, true);
        ensure_equals("the callback ran", storage.mCounts->mCalls, 1);
        ensure_equals("with success", storage.mCounts->mStatus, 0);
        ensure("done: refused", !xfer_manager.validateVFileForUpload(asset_id, LLAssetType::AT_NOTECARD));
        ensure_equals("nothing is kept", storage.numUploads(), size_t(0));

        // a failed upload ends it too
        storage.queueUpload(asset_id, LLAssetType::AT_NOTECARD);
        storage.finishUpload(asset_id, LLAssetType::AT_NOTECARD, false);
        ensure("failed: refused", !xfer_manager.validateVFileForUpload(asset_id, LLAssetType::AT_NOTECARD));

        // deleted (the pending request is dropped)
        storage.queueUpload(asset_id, LLAssetType::AT_NOTECARD);
        ensure("queued again: allowed", xfer_manager.validateVFileForUpload(asset_id, LLAssetType::AT_NOTECARD));
        ensure("deleted", storage.deletePendingRequest(LLAssetStorage::RT_UPLOAD, LLAssetType::AT_NOTECARD, asset_id));
        ensure("deleted: refused", !xfer_manager.validateVFileForUpload(asset_id, LLAssetType::AT_NOTECARD));

        // the circuit is gone or the viewer shuts down
        storage.queueUpload(asset_id, LLAssetType::AT_NOTECARD);
        storage.queueUpload(other_id, LLAssetType::AT_GESTURE);
        storage.abortAll();
        ensure("aborted: refused", !xfer_manager.validateVFileForUpload(asset_id, LLAssetType::AT_NOTECARD));
        ensure("aborted: refused too", !xfer_manager.validateVFileForUpload(other_id, LLAssetType::AT_GESTURE));
        ensure_equals("nothing is kept after the abort", storage.numUploads(), size_t(0));
    }

    // A request for a cached asset is refused unless it is an upload in progress (same id and type), and
    // answered with an abort. Refused: no xfer is made. Allowed: one is made (and removed, its send fails here).
    template<> template<>
    void llmessage_server_object_t::test<10>()
    {
        CountingXferManager xfer_manager;
        TestAssetStorage storage(&mSystem);
        AssetStorageScope scope(&storage);
        LockMessageChecker checker(&mSystem);

        LLUUID asset_id;
        asset_id.generate();
        U8 packet_id = 1;
        auto request = [&](LLAssetType::EType type)
        {
            mSystem.queue(mHost, requestXferPacket(packet_id++, "", LL_PATH_NONE, asset_id, static_cast<S16>(type)));
            ensure("request is valid", mSystem.checkMessages(checker));
            xfer_manager.mRemoved = 0;
            xfer_manager.processFileRequest(&mSystem, nullptr);
        };

        const LLAssetType::EType types[] = { LLAssetType::AT_TEXTURE, LLAssetType::AT_NOTECARD, LLAssetType::AT_CLOTHING };
        for (LLAssetType::EType type : types)
        {
            request(type);
            ensure("validated, and refused", xfer_manager.mValidated > 0 && !xfer_manager.mLastResult);
            ensure_equals("no xfer for a vfile that is no upload", xfer_manager.mRemoved, 0);
            ensure("nothing queued", xfer_manager.mSendList.empty());
        }

        // an upload of the same id and another type does not open the other types
        storage.queueUpload(asset_id, LLAssetType::AT_NOTECARD);
        request(LLAssetType::AT_TEXTURE);
        ensure("another type: refused", !xfer_manager.mLastResult);
        ensure_equals("another type: no xfer", xfer_manager.mRemoved, 0);

        // the upload itself is allowed: an xfer is made (its send fails: no cache file)
        request(LLAssetType::AT_NOTECARD);
        ensure("the upload: allowed", xfer_manager.mLastResult);
        ensure_equals("the upload: an xfer was made and removed", xfer_manager.mRemoved, 1);
        ensure("nothing is left queued", xfer_manager.mSendList.empty());
    }
}
