// SPDX-License-Identifier: GPL-3.0-or-later
// Supply region and message-system boundaries. batches.inc contains all three
// production methods, including candidate coalescing and packet construction.
#include "../../indra/newview/llattachmenttraffic.h"

#include <cassert>
#include <iostream>
#include <list>
#include <utility>
#include <vector>

using U32 = std::uint32_t;
using S32 = std::int32_t;
using LLAttachmentTraffic::Send;
using Block = std::pair<U32, U32>; // local ID, cache miss type
using Blocks = std::vector<Block>;

enum Field
{
    _PREHASH_RequestMultipleObjects, _PREHASH_AgentData, _PREHASH_AgentID,
    _PREHASH_SessionID, _PREHASH_ObjectData, _PREHASH_CacheMissType, _PREHASH_ID
};
#define LL_DEBUGS(channel) if (false) std::cerr
#define LL_ENDL '\n'

struct Agent
{
    U32 getID() const { return 11; }
    U32 getSessionID() const { return 22; }
} gAgent;

struct LLMessageSystem
{
    U32 mPacketsOut = 0;
    S32 mSendPacketFailureCount = 0;
    std::vector<Blocks> packets;
    Field next = _PREHASH_RequestMultipleObjects;
    U32 type = 0;

    void newMessageFast(Field field)
    {
        assert(next == _PREHASH_RequestMultipleObjects && field == next);
        packets.emplace_back();
        next = _PREHASH_AgentData;
    }
    void nextBlockFast(Field field)
    {
        assert(field == next && (field == _PREHASH_AgentData || field == _PREHASH_ObjectData));
        next = field == _PREHASH_AgentData ? _PREHASH_AgentID : _PREHASH_CacheMissType;
    }
    void addUUIDFast(Field field, U32 id)
    {
        assert(field == next && (field == _PREHASH_AgentID || field == _PREHASH_SessionID));
        assert(id == (field == _PREHASH_AgentID ? gAgent.getID() : gAgent.getSessionID()));
        next = field == _PREHASH_AgentID ? _PREHASH_SessionID : _PREHASH_ObjectData;
    }
    void addU8Fast(Field field, U32 value)
    {
        assert(next == _PREHASH_CacheMissType && field == next);
        type = value;
        next = _PREHASH_ID;
    }
    void addU32Fast(Field field, U32 id)
    {
        assert(next == _PREHASH_ID && field == next);
        packets.back().emplace_back(id, type);
        next = _PREHASH_ObjectData;
    }
} messages;
auto* gMessageSystem = &messages;

struct LLViewerStatsRecorder
{
    std::vector<S32> events;
    static LLViewerStatsRecorder& instance() { static LLViewerStatsRecorder recorder; return recorder; }
    void requestCacheMissesEvent(S32 count) { events.push_back(count); }
};

class LLViewerRegion
{
public:
    enum eCacheMissType { CACHE_MISS_TYPE_TOTAL, CACHE_MISS_TYPE_CRC, CACHE_MISS_TYPE_NONE };
    struct CacheMissItem
    {
        U32 mID;
        eCacheMissType mType;
        using cache_miss_list_t = std::list<CacheMissItem>;
    };
    bool mCacheDirty = false;
    U32 mRegionCacheMissCount = 0;
    CacheMissItem::cache_miss_list_t mCacheMissList;
    void addCacheMiss(U32 id, eCacheMissType kind);
    void addCacheMissFull(U32 id);
    void requestCacheMisses();
    void sendReliableMessage();
};

namespace LLAttachmentDelivery
{
struct Requests { std::array<U32, 16> ids{}; U32 count = 0; };
}

struct Fixture
{
    LLViewerRegion region;
    LLAttachmentDelivery::Requests candidates;
    U32 takes = 0;
    std::vector<U32> forced;
    std::vector<Send> outcomes;
    std::size_t announced = 0, emitted = 0, recorded = 0;
} fixture;

static void check_batch(LLViewerRegion* region, const U32* ids, U32 count)
{
    assert(region == &fixture.region);
    const auto& blocks = messages.packets.back();
    assert(count > 0 && count <= 255 && blocks.size() == count);
    for (U32 i = 0; i < count; ++i) assert(ids[i] == blocks[i].first);
}

namespace LLAttachmentDelivery
{
Requests takeRequests(LLViewerRegion& region)
{
    assert(&region == &fixture.region);
    ++fixture.takes;
    return std::exchange(fixture.candidates, Requests{});
}

void requested(LLViewerRegion* region, const U32* ids, U32 count)
{
    assert(fixture.emitted == fixture.recorded + 1);
    assert(fixture.outcomes.at(fixture.recorded) != Send::Refused);
    check_batch(region, ids, count);
    ++fixture.announced;
}
}

void LLViewerRegion::sendReliableMessage()
{
    assert(this == &fixture.region && messages.next == _PREHASH_ObjectData);
    assert(fixture.emitted == fixture.recorded);
    const Send result = fixture.outcomes.at(fixture.emitted++);
    if (result != Send::Refused) ++messages.mPacketsOut;
    if (result == Send::Failed) ++messages.mSendPacketFailureCount;
    messages.next = _PREHASH_RequestMultipleObjects;
}

namespace LLAttachmentTraffic
{
void miss(LLViewerRegion* region, U32 id, Miss kind)
{
    assert(region == &fixture.region && kind == Miss::Forced);
    fixture.forced.push_back(id);
}
void sent(LLViewerRegion* region, const U32* ids, U32 count, Send result)
{
    assert(fixture.emitted == fixture.recorded + 1);
    check_batch(region, ids, count);
    assert(result == fixture.outcomes.at(fixture.recorded));
    ++fixture.recorded;
}
}

#include "batches.inc"

namespace
{
constexpr auto total = LLViewerRegion::CACHE_MISS_TYPE_TOTAL;
constexpr auto crc = LLViewerRegion::CACHE_MISS_TYPE_CRC;

void reset()
{
    fixture = Fixture{};
    messages = LLMessageSystem{};
    LLViewerStatsRecorder::instance().events.clear();
}

void run(const Blocks& expected, std::vector<Send> outcomes, const std::vector<U32>& forced)
{
    auto& region = fixture.region;
    fixture.outcomes = std::move(outcomes);
    region.requestCacheMisses();
    assert(fixture.takes == 1 && fixture.candidates.count == 0);
    assert(region.mCacheMissList.empty() && region.mCacheDirty == !expected.empty());
    assert(region.mRegionCacheMissCount == expected.size() && fixture.forced == forced);
    const auto& events = LLViewerStatsRecorder::instance().events;
    if (expected.empty()) assert(events.empty());
    else assert(events.size() == 1 && events[0] == static_cast<S32>(expected.size()));
    const auto packets = (expected.size() + 254) / 255;
    assert(messages.packets.size() == packets && fixture.outcomes.size() == packets);
    const auto refused = std::count(fixture.outcomes.begin(), fixture.outcomes.end(), Send::Refused);
    assert(fixture.announced + refused == packets && fixture.emitted == packets && fixture.recorded == packets);
    std::size_t offset = 0;
    for (const auto& packet : messages.packets)
    {
        assert(packet.size() == std::min<std::size_t>(255, expected.size() - offset));
        for (const auto& block : packet)
        {
            assert(block == expected.at(offset));
            ++offset;
        }
    }
    assert(offset == expected.size());
    // An empty next flush may not repeat any send, even after refusal or failure.
    region.mCacheDirty = false;
    region.requestCacheMisses();
    assert(fixture.takes == 2 && !region.mCacheDirty && fixture.emitted == packets);
    assert(messages.packets.size() == packets && events.size() == (expected.empty() ? 0u : 1u));
}

Blocks existing(U32 count)
{
    Blocks expected;
    for (U32 i = 1; i <= count; ++i)
    {
        const auto type = i % 2 ? crc : total;
        fixture.region.addCacheMiss(i, type);
        expected.emplace_back(i, type);
    }
    return expected;
}
}

int main()
{
    for (U32 count : {0, 1, 254, 255, 256, 509, 510, 511})
    {
        reset();
        run(existing(count), std::vector<Send>((count + 254) / 255, Send::Sent), {});
    }

    for (Send outcome : {Send::Sent, Send::Refused, Send::Failed})
    {
        reset();
        fixture.candidates = {{17, 25}, 2};
        run({{17, total}, {25, total}}, {outcome}, {17, 25});

        reset();
        fixture.region.addCacheMiss(17, crc);
        fixture.region.addCacheMissFull(25);
        fixture.region.addCacheMiss(17, total);
        fixture.region.addCacheMiss(33, crc);
        fixture.candidates = {{17, 25, 33}, 3};
        // Preserve pre-existing duplicates and miss types without adding a copy.
        run({{17, crc}, {25, total}, {17, total}, {33, crc}}, {outcome}, {25});
    }

    for (U32 count : {239, 240, 254, 255, 256, 494, 495, 509, 510, 511})
    {
        reset();
        auto expected = existing(count);
        fixture.candidates.count = 16;
        std::vector<U32> forced;
        for (U32 i = 0; i < 16; ++i)
        {
            fixture.candidates.ids[i] = count + i + 1;
            forced.push_back(count + i + 1);
            expected.emplace_back(count + i + 1, total);
        }
        std::vector<Send> outcomes{Send::Sent, Send::Refused, Send::Failed};
        outcomes.resize((expected.size() + 254) / 255);
        run(expected, outcomes, forced);
    }
    reset();
    auto expected = existing(510);
    fixture.candidates = {{1, 255, 256, 510, 711}, 5};
    expected.emplace_back(711, total);
    run(expected, {Send::Failed, Send::Refused, Send::Sent}, {711});
    std::cout << "attachment request batch tests passed\n";
}
