# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline regressions for work limits, retry ordering and retained mesh metadata."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[2]


def section(file, first, after):
    source = (REPO / file).read_text(encoding="utf-8-sig")
    start = source.index(first)
    return source[start:source.index(after, start)]


class ViewerLoadingBounds(unittest.TestCase):
    def compile_and_run(self, source):
        scratch = REPO / ".fixture-tmp"
        scratch.mkdir(exist_ok=True)
        env = dict(os.environ, TMPDIR=str(scratch), TEMP=str(scratch), TMP=str(scratch))
        with tempfile.TemporaryDirectory(dir=scratch) as tmp:
            work = Path(tmp)
            (work / "test.cpp").write_text(source, encoding="utf-8")
            compiler = os.environ.get("CXX") or shutil.which("cl.exe") or "c++"
            includes = [str(REPO / "indra" / d) for d in ("llcorehttp", "llmessage", "newview")]
            if Path(compiler).stem.lower() in ("cl", "clang-cl"):
                command = [compiler, "/nologo", "/std:c++20", "/permissive-", "/EHsc", "/W4", "/WX",
                           *[f"/I{p}" for p in includes], "test.cpp", "/Fetest.exe"]
            else:
                command = [compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                           *[f"-I{p}" for p in includes], "test.cpp", "-o", "test.exe"]
            subprocess.run(command, check=True, cwd=work, env=env)
            subprocess.run([str(work / "test.exe")], check=True, cwd=work, env=env)

    def test_outfit_visibility_and_interest_reset(self):
        """Use the production identity, live-root and periodic reset checks."""
        src = "indra/newview/llattachmentdelivery.cpp"
        hdr = "indra/newview/llattachmentdelivery.h"
        self.compile_and_run(r"""
#include <array>
#include <cassert>
#include <chrono>
#include <map>
#include <vector>
using U8 = unsigned char;
using S32 = int;
using U32 = unsigned;
using LLUUID = unsigned;
bool reset = false;
int gSavedSettings;
template<class T> struct LLCachedControl {
    LLCachedControl(int, const char*) {}
    operator bool() const { return reset; }
};
struct LLViewerRegion {
    int resets = 0, modes = 0;
    bool ready = true;
    bool isAlive() const { return true; }
    bool capabilitiesReceived() const { return true; }
    bool isCapabilityAvailable(const char*) const { return true; }
    bool interestList360Ready() const { return ready; }
    void updateInterestListMode() { ++modes; }
    void resetInterestList() { ++resets; }
    auto& getHost() { return *this; }
    unsigned getAddress() const { return 0; }
    unsigned getPort() const { return 0; }
} here, there;
struct LLVOAvatar;
struct Joint {
    bool hud = false;
    std::vector<LLVOAvatar*> mAttachedObjects;
    bool getIsHUDAttachment() const { return hud; }
    S32 getNumObjects() const { return S32(mAttachedObjects.size()); }
    bool isObjectAttached(const LLVOAvatar* av) const {
        for(auto* obj : mAttachedObjects) if(obj == av) return true;
        return false;
    }
};
struct LLVOAvatar {
    LLViewerRegion* region = &here;
    LLVOAvatar* parent = nullptr;
    bool mIsDummy = false, dead = false, self = false;
    std::map<int,Joint*> mAttachmentPoints;
    auto getRegion() const { return region; }
    auto getParent() const { return parent; }
    bool isSelf() const { return self; }
    bool isDead() const { return dead; }
    bool isUIAvatar() const { return false; }
    bool isControlAvatar() const { return false; }
    bool isFullyLoaded() const { return true; }
    U32 getID() const { return 1; }
    U32 getLocalID() const { return 1; }
    auto* asAvatar() { return this; }
    int getAttachmentCount() const { return mAttachmentPoints.at(1)->getNumObjects(); }
} av, item, extra, *gAgentAvatarp=&av;
bool isAgentAvatarValid() { return true; }
struct Agent {
    auto* getRegion() { return &here; }
    bool interestList360Enabled() { return true; }
} gAgent;
struct List {
    U32 blocked = 0;
    LLVOAvatar* findObject(U32 id) { return id==1 ? &av : id==2 ? &item : nullptr; }
    bool isAttachmentBlocked(U32 id, bool) { return id==blocked; }
} gObjectList;
enum class TraceEvent {InterestReset};
struct Info { const char* detail; };
void traceArrival(TraceEvent, unsigned,unsigned,unsigned,unsigned,unsigned,Info) {}
""" + section(hdr, "struct Outfit", "void start()") + section(
            src, "using StartupClock", "const LLViewerObject* attachmentWearer") + r"""
struct Session {
    using Clock = StartupClock;
    LLViewerRegion* interestRegion = nullptr;
    Clock::time_point nextInterestCheck{};
    std::map<LLUUID,Wearer> people;
""" + section(src, "    static bool missingRoots", "std::unique_ptr<Session> session;") + r"""
Session state, *session = &state;
""" + section(src, "Wearer* lookup(", "\n}\n}") + "\n}\n" + section(
            src, "bool pendingOutfit(", "void depart(") + r"""
int main() {
    using namespace std::chrono_literals;
    Joint point, hud;
    hud.hud = true;
    av.mAttachmentPoints = {{1,&point},{2,&hud}};
    assert(pendingOutfit(av));
    av.self = true;
    assert(!pendingOutfit(av));
    av.self = false;
    auto& wearer = state.people[1];
    wearer.instance = &av;
    wearer.outfitRegion = &here;
    assert(pendingOutfit(av));
    wearer.revision = 1;
    assert(!pendingOutfit(av)); // accepted empty list
    wearer.outfit.tasks[2] = 1;
    point.mAttachedObjects = {&extra};
    item.parent = extra.parent = &av;
    assert(pendingOutfit(av)); // correct count, wrong UUID
    point.mAttachedObjects = {&item};
    assert(!pendingOutfit(av));
    item.region = &there;
    assert(pendingOutfit(av));
    item.region = &here;
    item.dead = true;
    assert(pendingOutfit(av));
    item.dead = false;
    wearer.outfit.tasks[2] = 0;
    wearer.outfit.tasks[3] = 2; // HUD
    assert(!pendingOutfit(av));
    wearer.outfit.unnamed = {1};
    assert(pendingOutfit(av));
    point.mAttachedObjects.push_back(&extra);
    assert(!pendingOutfit(av));
    wearer.outfit.unnamed = {0,0};
    assert(pendingOutfit(av));
    wearer.outfit.unnamed.clear();
    item.parent = nullptr;
    assert(pendingOutfit(av));
    gObjectList.blocked = 2;
    assert(!pendingOutfit(av));
    gObjectList.blocked = 0;
    wearer.outfitRegion = &there;
    assert(pendingOutfit(av));
    wearer.outfitRegion = &here;
    auto t = Session::Clock::now();
    state.checkInterest(t);
    state.checkInterest(t+120s);
    assert(here.resets==0);
    here.ready = false;
    state.checkInterest(t+240s);
    assert(here.modes==1 && here.resets==0);
    here.ready = true;
    reset = true;
    state.checkInterest(t+360s);
    assert(here.resets==1);
    item.parent = &av;
    state.checkInterest(t+480s);
    assert(here.resets==1 && !pendingOutfit(av));
}
""")

    def test_avatar_arrival_trace(self):
        """Exercise the real table operations and diagnostic limits without a simulator."""
        objects = "indra/newview/llviewerobjectlist.cpp"
        delivery = "indra/newview/llattachmentdelivery.cpp"
        header = "indra/newview/llattachmentdelivery.h"
        self.compile_and_run(r"""
#include <array>
#include <cassert>
#include <chrono>
#include <map>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <vector>
using U8 = unsigned char;
using S32 = int;
using U32 = unsigned;
using U64 = unsigned long long;
struct LLUUID {
    U32 value = 0;
    static const LLUUID null;
    auto operator<=>(const LLUUID&) const = default;
    bool isNull() const { return !value; }
    bool notNull() const { return !!value; }
};
const LLUUID LLUUID::null{};
std::ostream& operator<<(std::ostream& os, LLUUID id) { return os << id.value; }
bool enabled = false, main_thread = true;
bool on_main_thread() { return main_thread; }
std::vector<std::string> lines;
char endLine() { return '\n'; }
#define LL_DEBUGS(tag) do { if (enabled) { std::ostringstream _out; _out
#define LL_CONT _out
#define LL_ENDL endLine(); lines.push_back(_out.str()); } } while (false)
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_NETWORK
struct LLViewerRegion {
    const auto& getHost() const { return *this; }
    U32 getAddress() const { return 1; }
    U32 getPort() const { return 2; }
    LLUUID getRegionID() const { return {99}; }
} region;
struct Agent { LLViewerRegion* getRegion() { return &region; } } gAgent;
struct LLViewerObject {
    LLUUID id;
    U32 mLocalID, mRegionIndex = 0;
    bool avatar = true;
    const LLUUID& getID() const { return id; }
    U32 getLocalID() const { return mLocalID; }
    bool isAvatar() const { return avatar; }
    bool isDead() const { return false; }
    LLViewerRegion* getRegion() const { return &region; }
    LLViewerObject* getParent() const { return nullptr; }
    LLViewerObject* asAvatar() { return this; }
    bool isFullyLoaded() const { return true; }
    struct Joint {
        bool getIsHUDAttachment() const { return false; }
        bool isObjectAttached(const LLViewerObject*) const { return false; }
    };
    std::map<S32, Joint*> mAttachmentPoints{};
};
using LLVOAvatar = LLViewerObject;
struct LLViewerObjectList {
    U32 sSimulatorMachineIndex = 1;
    std::map<U64, U32> mIPAndPortToIndex;
    std::unordered_map<U64, LLUUID> mIndexAndLocalIDToUUID;
    std::map<LLUUID, LLViewerObject> live;
    LLViewerObject* findObject(LLUUID id) {
        auto it = live.find(id);
        return it == live.end() ? nullptr : &it->second;
    }
    bool isAttachmentBlocked(LLUUID, bool) const { return false; }
    LLUUID peekUUIDFromLocal(U32, U32, U32) const;
    bool removeFromLocalIDTable(LLViewerObject*);
    void setUUIDAndLocal(const LLUUID&, U32, U32, U32, LLViewerObject*);
} gObjectList;
namespace LLAttachmentDelivery {
""" + section(header, "struct Outfit", "void start()") + section(header, "enum class TraceEvent", "\n}\n") + section(
            delivery, "using StartupClock", "const LLViewerObject* attachmentWearer") + section(
            delivery, "struct Session", "    struct ChildMiss") + r"""
    void clearChildRequests() {}
} state, *session = &state;
""" + section(delivery, "void traceWearer(", "Wearer* lookup(") + section(
            delivery, "void restartInterestClock()", "void tick(") + section(
            delivery, "void traceArrival(", "void finish()") + r"""
}
""" + section(objects, "LLUUID LLViewerObjectList::peekUUIDFromLocal", "void LLViewerObjectList::getUUIDFromLocal") + section(
            objects, "bool LLViewerObjectList::removeFromLocalIDTable", "S32 gFullObjectUpdates") + r"""
using namespace LLAttachmentDelivery;
bool last(const char* text) { return !lines.empty() && lines.back().find(text) != std::string::npos; }
int main() {
    auto& list = gObjectList;
    const auto miss = [](U32 port) { traceArrival(TraceEvent::UnknownLocal, {}, 7, 0, 1, port); };
    const auto now = Session::Clock::now();
    LLViewerObject a{{42}, 7}, b{{43}, 7, 0, false};
    miss(2);
    traceSnapshot(now);
    list.setUUIDAndLocal(a.id, 7, 1, 2, &a);
    assert(list.removeFromLocalIDTable(&a));
    enabled = true;
    main_thread = false;
    miss(2);
    main_thread = true;
    assert(lines.empty() && state.traceUnknown.empty() && !state.snapshots);
    assert(list.peekUUIDFromLocal(7, 1, 3).isNull() && list.mIPAndPortToIndex.size() == 1);
    assert(list.mIndexAndLocalIDToUUID.empty());
    miss(2);
    miss(2);
    miss(3);
    assert(lines.size() == 2 && state.traceUnknown.size() == 2);
    list.setUUIDAndLocal(a.id, 7, 1, 2, &a);
    assert(last("avatar_mapping sequence=3") && last("miss_sequence=1 "));
    traceArrival(TraceEvent::CacheRecovery, a.id, 7, 0, 1, 2, {.mapped = b.id});
    assert(last("uuid=42 ") && last("input_uuid=43 ") && last("mapped=42 "));
    traceArrival(TraceEvent::LiveOrphan, {}, 9, 7, 1, 2);
    assert(last("parent_mapped=42 "));
    list.setUUIDAndLocal(b.id, 7, 1, 2, &b);
    assert(last("object_mapping") && last("previous=42 "));
    assert(!list.removeFromLocalIDTable(&a) && last("detail=mismatch"));
    assert(list.peekUUIDFromLocal(7, 1, 2) == b.id);
    assert(list.removeFromLocalIDTable(&b));
    assert(!list.removeFromLocalIDTable(&a) && last("detail=absent"));
    miss(2);
    assert(last("unknown_local") && state.traceUnknown.size() == 2);
    traceArrival(TraceEvent::Kill, {}, 7, 0, 1, 2);
    assert(last("kill") && last("miss_sequence="));
    list.setUUIDAndLocal(a.id, 7, 1, 2, &a);
    assert(!last("miss_sequence="));
    list.setUUIDAndLocal(b.id, 7, 1, 3, &b);
    assert(last("object_mapping") && last("miss_sequence=2 ") && state.traceUnknown.empty());
    assert(list.removeFromLocalIDTable(&a) && last("detail=erased"));

    changeRegion();
    const auto before = state.sequence;
    for (U32 n = 0; n < 2100; ++n) miss(n);
    assert(last("limit_reached=1") && state.sequence == before + 2048);
    restartInterestClock();
    assert(state.traceUnknown.size() == 2048);
    traceArrival(TraceEvent::AcceptedAppearance, a.id, 7, 0, 1, 2, {.expected = 5});
    assert(last("parent=0 ") && last("expected=5 ") && last("mapped=0 "));
    changeRegion();
    assert(state.traceUnknown.empty());
    miss(2);
    assert(last("visit=2 ") && state.sequence == before + 2050);
    for (U32 n = 1; n <= 257; ++n) {
        auto& obj = list.live[{n}];
        obj.id = {n};
        obj.mLocalID = n;
        state.people[obj.id].instance = &obj;
    }
    auto& first = state.people[{1}];
    first.outfitRegion = &region;
    for (U32 n = 300; n < 2350; ++n) first.outfit.tasks[{n}] = 0;
    traceSnapshot(now);
    assert(last("avatars=256 avatars_truncated=1 roots=2048 roots_truncated=1"));
    first.outfitRegion = nullptr;
    const auto count = lines.size();
    traceSnapshot(now + std::chrono::seconds(29));
    assert(lines.size() == count);
    for (int n = 1; n <= 7; ++n) traceSnapshot(now + std::chrono::seconds(30*n));
    assert(lines.size() == count + 6*257 && last("snapshot=7 ") && last("roots=0 "));
    changeRegion();
    traceSnapshot(now);
    assert(last("visit=3 snapshot=1 "));
}
""")

    def test_retry_deadlines_and_cancellation(self):
        self.compile_and_run(r"""
#include <cassert>
#include <memory>
#define _LLCORE_HTTP_OPREQUEST_H_
namespace LLCore {
using HttpHandle = int;
struct HttpOpRequest {
    using ptr_t = std::shared_ptr<HttpOpRequest>;
    int mPolicyRetryAt, handle;
    HttpHandle getHandle() const { return handle; }
};
}
#include "_httpretryqueue.h"
int main() {
    LLCore::HttpRetryQueue q;
    for (int n : {29000, 1000, 14000, 5000, 3000, 4000})
        q.push(std::make_shared<LLCore::HttpOpRequest>(n, n));
    assert(q.top()->mPolicyRetryAt == 1000);
    assert(q.remove(3000)->getHandle() == 3000);
    assert(!q.remove(1));
    for (int n : {1000, 4000, 5000, 14000, 29000}) {
        assert(q.top()->mPolicyRetryAt == n);
        q.pop();
    }
    assert(q.empty());
    // Erasing the first entry shifts the next container element into its
    // place, but that element is not necessarily the next due request.
    for (int n : {1000, 4000, 2000, 5000, 6000, 3000})
        q.push(std::make_shared<LLCore::HttpOpRequest>(n, n));
    assert(q.remove(1000)->getHandle() == 1000);
    for (int n : {2000, 3000, 4000, 5000, 6000}) {
        assert(q.top()->mPolicyRetryAt == n);
        q.pop();
    }
}
""")

    def test_full_packet_ring_preserves_older_packets(self):
        self.compile_and_run(r"""
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
using S16 = std::int16_t;
using S32 = std::int32_t;
using F32 = float;
using std::size_t;
struct LLHost {};
struct LLPacketBuffer {
    int id = -1;
    LLPacketBuffer(LLHost, std::nullptr_t, int) {}
    int getSize() const { return 1; }
};
""" + section("indra/llcommon/lldefs.h", "template <typename T>\nconstexpr auto llmin", "template <typename A, typename MIN") + r"""
#define llassert assert
#define LL_LLPACKETBUFFER_H
#include "llpacketring.h"
""" + section("indra/llmessage/llpacketring.cpp", "constexpr size_t MAX_BUFFER_RING_SIZE",
              "F32 LLPacketRing::getBufferLoadRate") + r"""
int main() {
    LLPacketRing ring;
    LLPacketBuffer p(LLHost{}, nullptr, 0);
    for (int i = 0; i < 8192; ++i) {
        p.id = i;
        assert(ring.pushPacket(p));
    }
    p.id = 8192;
    assert(!ring.pushPacket(p));
    assert(ring.getNumBufferedBytes() == 8192);
    for (int i = 0; i < 8192; ++i) {
        assert(ring.popPacket(p));
        assert(p.id == i);
    }
    assert(!ring.popPacket(p));
    assert(ring.pushPacket(p));
}
""")

    def test_busy_frames_share_receive_and_dispatch_deadline(self):
        loop = section("indra/newview/llappviewer.cpp",
                       "        using Clock = LLMessageSystem::ReceiveClock;",
                       "        // Handle per-frame message system processing.")
        cap = section("indra/llmessage/message.h", "const S32 MESSAGE_MAX_PER_FRAME", "\n")
        throttle = section("indra/newview/llviewerthrottle.cpp", "void LLViewerThrottle::setBufferLoadRate(",
                           "void LLViewerThrottle::updateDynamicThrottle()")
        self.compile_and_run(r"""
#include <algorithm>
#include <cassert>
#include <chrono>
using S32 = int;
using F32 = float;
int dispatches = 0;
bool offer_work = true;
struct LLMessageSystem {
    struct ReceiveClock {
        using time_point = std::chrono::steady_clock::time_point;
        inline static time_point current{};
        static time_point now() { return current; }
    };
    static S32 getNumBufferedPackets() { return 0; }
    static void drainUdpSocket(ReceiveClock::time_point deadline) {
        if (offer_work) ReceiveClock::current = deadline; // offer work for the entire pre-drain
    }
    static bool poll(float timeout) { assert(timeout == 0.f); return offer_work; }
} system_instance, *gMessageSystem = &system_instance;
struct LockMessageChecker {
    explicit LockMessageChecker(LLMessageSystem*) {}
    bool checkAllMessages(int, const void*, LLMessageSystem::ReceiveClock::time_point deadline) {
        if (!offer_work) return false;
        using Clock = LLMessageSystem::ReceiveClock;
        assert(Clock::now() < deadline);
        ++dispatches;
        Clock::current += std::chrono::microseconds(2800);
        return true;
    }
};
struct LLViewerThrottle {
    F32 mBufferLoadRate = 0.f;
    void setBufferLoadRate(F32, bool);
};
constexpr F32 HIGH_BUFFER_LOAD_TRESHOLD = 1.f;
constexpr auto llmax(F32 a, F32 b) { return std::max(a, b); }
""" + throttle + r"""
int gFrameCount = 0;
void* gServicePump = nullptr;
bool gDoDisconnect = false;
""" + cap + r"""
bool frame() {
    bool socket_backlogged = false;
""" + loop + r"""
    return socket_backlogged;
}
int main() {
    using Clock = LLMessageSystem::ReceiveClock;
    LLViewerThrottle throttle;
    for (int frame_id = 0; frame_id < 300; ++frame_id) {
        const auto start = Clock::now();
        const int before = dispatches;
        const bool backlogged = frame();
        assert(dispatches > before);
        assert(Clock::now() - start >= std::chrono::milliseconds(20));
        assert(Clock::now() - start < std::chrono::microseconds(22800));
        assert(backlogged);
        throttle.setBufferLoadRate(0.f, backlogged);
        assert(throttle.mBufferLoadRate >= HIGH_BUFFER_LOAD_TRESHOLD);
    }
    offer_work = false;
    const bool backlogged = frame();
    assert(!backlogged);
    throttle.setBufferLoadRate(0.f, backlogged);
    assert(throttle.mBufferLoadRate >= HIGH_BUFFER_LOAD_TRESHOLD); // retain pressure until timer samples it
}
""")

    def test_predrain_refreshes_packet_arrival_time(self):
        drain = section("indra/llmessage/message.cpp", "S32 LLMessageSystem::drainUdpSocket(",
                        "bool LLMessageSystem::computeDrop()")
        self.compile_and_run(r"""
#include <cassert>
#include <chrono>
using S32 = int;
int totalTime() { return 5000; }
struct LLMessageSystem {
    using ReceiveClock = std::chrono::steady_clock;
    using ReceiveDeadline = ReceiveClock::time_point;
    int mCurrentMessageTime = 0, mNumDroppedPackets = 0, buffered = 0;
    S32 getNumBufferedPackets() const { return buffered; }
    S32 bufferInboundPacket() {
        assert(mCurrentMessageTime == totalTime());
        return ++buffered;
    }
    S32 drainUdpSocket(ReceiveDeadline, S32);
};
""" + drain + r"""
int main() {
    LLMessageSystem messages;
    assert(messages.drainUdpSocket(LLMessageSystem::ReceiveDeadline::max(), 2) == 2);
    assert(messages.mNumDroppedPackets == 0);
}
""")

    def test_metadata_budget_and_pins(self):
        self.compile_and_run(r"""
#include <cassert>
#include <memory>
#include "llmeshmetadatacache.h"
int main() {
    LLMeshMetadataCache<int, std::shared_ptr<int>> cache;
    auto rendered = std::make_shared<int>(7);
    cache.tryEmplace(7, rendered);
    cache.tryEmplace(8, std::make_shared<int>(8));
    cache.tryEmplace(9, std::make_shared<int>(9));
    assert(*cache.find(8)->second == 8); // mark as newer than 9
    const auto over_budget = [&] { return cache.size() > 2; };
    const auto pinned = [](int, const auto& p) { return p.use_count() > 1; };
    int removed = 0;
    const auto evict = [&](const auto& p) { removed = *p; };
    cache.trim(1, over_budget, pinned, evict);
    assert(!removed); // visited only the oldest, pinned entry
    cache.trim(2, over_budget, pinned, evict);
    assert(removed == 9 && cache.size() == 2 && *rendered == 7);
    assert(cache.find(9) == cache.end());
    cache.tryEmplace(9, std::make_shared<int>(90)); // reload after a miss
    rendered.reset();
    cache.trim(3, over_budget, pinned, evict);
    assert(cache.size() == 2 && *cache.find(9)->second == 90);
    cache.clear();
    assert(cache.size() == 0);
}
""")

    def test_attachment_inventory_lookup(self):
        lookup = (REPO / "indra/newview/llviewerjointattachment.cpp").read_text(encoding="utf-8-sig")
        lookup = lookup[lookup.index("const LLViewerObject *LLViewerJointAttachment::getAttachedObject("):]
        self.compile_and_run(r"""
#include <cassert>
#include <utility>
#include <vector>
struct LLUUID {
    int id;
    bool isNull() const { return !id; }
    bool operator==(const LLUUID&) const = default;
};
struct LLViewerObject {
    LLUUID item_id;
    bool dead;
    const LLUUID& getAttachmentItemID() const { return item_id; }
    bool isDead() const { return dead; }
};
struct LLViewerJointAttachment {
    struct Ref {
        LLViewerObject* ptr;
        LLViewerObject* get() const { return ptr; }
    };
    using attachedobjs_vec_t = std::vector<Ref>;
    attachedobjs_vec_t mAttachedObjects;
    LLViewerObject* getAttachedObject(const LLUUID&);
    const LLViewerObject* getAttachedObject(const LLUUID&) const;
};
""" + lookup + r"""
int main() {
    LLViewerObject unnamed{{0}, false}, old{{20}, true}, live{{20}, false};
    LLViewerJointAttachment joint{{{&unnamed}, {&old}, {&live}}};
    assert(!joint.getAttachedObject({0}));
    assert(joint.getAttachedObject({20}) == &live);
    assert(!joint.getAttachedObject({21}));
}
""")

    def test_missing_convex_block_completes_the_ask(self):
        fetch = section("indra/newview/llmeshrepository.cpp",
                        "bool LLMeshRepoThread::fetchMeshDecomposition(",
                        "bool LLMeshRepoThread::fetchMeshPhysicsShape(")
        self.compile_and_run(r"""
#include <cassert>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
using LLUUID = int;
using S32 = int;
using U32 = unsigned;
using U8 = unsigned char;
constexpr S32 MAX_MESH_VERSION = 9, CACHE_PREAMBLE_SIZE = 0;
constexpr int LLCORE_HTTP_HANDLE_INVALID = 0;
namespace LLCore { using HttpHandle = int; }
#define LL_PROFILE_ZONE_SCOPED ((void)0)
#define LL_WARNS(x) log_stream
#define LL_ENDL std::endl
std::ostringstream log_stream;
namespace LLAssetType { constexpr int AT_MESH = 1; }
struct LLFileSystem {
    LLFileSystem(int, int) {}
    int getSize() { return 0; }
    void seek(int) {}
    void read(U8*, int) {}
};
struct LLMeshRepository {
    inline static int sMeshRequestCount = 0, sCacheBytesRead = 0, sCacheReads = 0;
};
struct Mutex { void lock() {} void unlock() {} };
struct Header {
    S32 mHeaderSize = -1;
    S32 mVersion = 1, mPhysicsConvexOffset = 0, mPhysicsConvexSize = 0;
    bool mPhysicsConvexInCache = false;
};
struct Handler { bool mProcessed = false; int mHttpHandle = 0; virtual ~Handler() = default; };
struct LLMeshHandlerBase { using ptr_t = std::shared_ptr<Handler>; };
struct LLMeshDecompositionHandler : Handler { LLMeshDecompositionHandler(int, int, int) {} };
struct Status { std::string toString() { return {}; } std::string toTerseString() { return {}; } };
S32 llmin(S32 a, S32 b) { return a < b ? a : b; }
struct LLMeshRepoThread {
    Mutex mutex, *mHeaderMutex = &mutex;
    std::map<int, Header> mMeshHeader;
    std::set<LLMeshHandlerBase::ptr_t> mHttpRequestSet;
    int mID = 0, terminal = 0;
    Status mHttpStatus;
    void askFailed(int id, bool physics, bool final = false) {
        assert(!physics && final);
        terminal = id;
    }
    U8* getDiskCacheBuffer(S32) { return nullptr; }
    bool decompositionReceived(int, U8*, S32) { return false; }
    void constructUrl(int, std::string*, int*) {}
    int getByteRange(const std::string&, int, int, int, LLMeshHandlerBase::ptr_t) { return 0; }
    bool fetchMeshDecomposition(const LLUUID&);
};
""" + fetch + r"""
int main() {
    LLMeshRepoThread repo;
    assert(!repo.fetchMeshDecomposition(1) && repo.terminal == 0);
    repo.mMeshHeader[2].mHeaderSize = 10;
    assert(repo.fetchMeshDecomposition(2) && repo.terminal == 2);
    repo.mMeshHeader[3].mHeaderSize = -1;
    assert(repo.fetchMeshDecomposition(3) && repo.terminal == 3);
    repo.mMeshHeader[4].mHeaderSize = 10;
    repo.mMeshHeader[4].mPhysicsConvexSize = 10;
    assert(!repo.fetchMeshDecomposition(4) && repo.terminal == 3);
}
""")

    def test_decomposition_eviction_restores_only_usable_data(self):
        source = (REPO / "indra/newview/llmeshrepository.cpp").read_text(encoding="utf-8-sig")
        start = source.index("        LLMutexTrylock mesh_lock(mMeshMutex);",
                             source.index("sCacheBytesHeaders.store(headers.size()"))
        end = source.index("\n    }\n\n    // For major operations", start)
        trim = source[start:end]
        self.compile_and_run(r"""
#include <cassert>
#include <map>
#include <memory>
#include <set>
#include <vector>
#include "llmeshmetadatacache.h"
using LLUUID = int;
using U64 = unsigned long long;
U64 sCacheBytesDecomps = 0;
constexpr U64 DECOMPOSITION_BUDGET = 32 * 1024 * 1024;
struct LLMutexTrylock {
    explicit LLMutexTrylock(int&) {}
    bool isLocked() const { return true; }
};
struct Decomposition {
    LLUUID mMeshID;
    std::vector<int> mHull, mBaseHull;
    U64 sizeBytes() const { return DECOMPOSITION_BUDGET + 1; }
};
using DecompositionPtr = std::shared_ptr<Decomposition>;
struct Repository {
    enum class PhysicsAsk { Pending, Terminal };
    int mMeshMutex = 0;
    std::set<int> mHeaderUsers;
    std::map<int, PhysicsAsk> mLoadingDecompositions;
    LLMeshMetadataCache<int, DecompositionPtr> mDecompositionMap;
    void trim() {
""" + trim + r"""
    }
    void check(int id, bool usable, PhysicsAsk state, bool remains) {
        auto data = std::make_shared<Decomposition>();
        data->mMeshID = id;
        if (usable) data->mHull.push_back(1);
        sCacheBytesDecomps = data->sizeBytes();
        mDecompositionMap.tryEmplace(id, std::move(data));
        mLoadingDecompositions.emplace(id, state);
        trim();
        assert(mDecompositionMap.size() == 0);
        assert(mLoadingDecompositions.contains(id) == remains);
    }
};
int main() {
    Repository repo;
    repo.check(1, true, Repository::PhysicsAsk::Terminal, false);
    repo.check(2, false, Repository::PhysicsAsk::Terminal, true);
    repo.check(3, true, Repository::PhysicsAsk::Pending, true);
}
""")

    def test_unknown_kill_cancels_child_recovery(self):
        unknown_kill = section("indra/newview/llviewermessage.cpp",
                               "        gObjectList.getUUIDFromLocal(id, local_id, ip, port);",
                               "        else\n")
        self.compile_and_run(r"""
#include <cassert>
#include <sstream>
using U32 = unsigned;
struct LLUUID {
    int id = 0;
    static const LLUUID null;
    bool operator==(const LLUUID&) const = default;
};
const LLUUID LLUUID::null{};
struct LLViewerRegion {};
struct ObjectList {
    void getUUIDFromLocal(LLUUID& id, U32, U32, U32) { id = {}; }
} gObjectList;
namespace LLAttachmentDelivery {
U32 forgotten = 0;
enum class TraceEvent { Kill };
void traceArrival(TraceEvent, const LLUUID&, U32, U32, U32, U32) {}
void forgetCachedChild(const LLViewerRegion&, U32 id) { forgotten = id; }
}
std::ostringstream log_stream;
#define LL_DEBUGS(x) log_stream
#define LL_ENDL std::endl
int main() {
    LLViewerRegion region, *regionp = &region;
    LLUUID id;
    U32 local_id = 42, ip = 1, port = 2;
    for (int i = 0; i < 1; ++i) {
""" + unknown_kill + r"""
    }
    assert(LLAttachmentDelivery::forgotten == 42);
}
""")

    def compile_child_recovery(self, test):
        wearer = section("indra/newview/llattachmentdelivery.cpp", "const LLViewerObject* attachmentWearer(",
                         "struct Session")
        members = section("indra/newview/llattachmentdelivery.cpp", "    struct ChildMiss",
                          "    // Check delivery against the live scene.")
        enqueue = section("indra/newview/llattachmentdelivery.cpp", "bool recoverCachedChild(",
                          "void leaveRegion(")
        orphans = section("indra/newview/llviewerregion.cpp", "void LLViewerRegion::findOrphans(",
                          "void LLViewerRegion::decodeBoundingInfo(")
        reparent = section("indra/newview/llviewerobject.cpp", "        childp->afterReparent();",
                           "\n        if (childp->isAvatar())")
        self.compile_and_run(r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <map>
#include <vector>
using U32 = unsigned;
using std::size_t;
struct LLUUID {
    int id = 0;
    static const LLUUID null;
    bool isNull() const { return id == 0; }
    bool notNull() const { return !isNull(); }
    bool operator==(const LLUUID&) const = default;
};
const LLUUID LLUUID::null{};
struct LLViewerObject;
struct LLViewerRegion {
    std::map<U32, std::vector<U32>> mOrphanMap;
    std::map<U32, LLUUID> mDeferredAttachmentRoots;
    void findOrphans(const LLViewerObject&);
    void retryDeferredAttachmentOrphans();
    void forgetDeferredAttachmentOrphan(U32);
    void clearDeferredAttachmentOrphans();
    struct Entry {
        bool valid = true, available = false;
        U32 parent = 10;
        bool isValid() const { return valid; }
        U32 getParentID() const { return parent; }
        bool getEntry() { return available; }
    };
    void addVisibleChildCacheEntry(Entry*, Entry*) {}
    std::map<U32, Entry> entries;
    size_t cacheLookups = 0;
    std::vector<U32> requested;
    bool isAlive() const { return true; }
    const LLViewerRegion& getHost() const { return *this; }
    U32 getAddress() const { return 0; }
    U32 getPort() const { return 0; }
    void addCacheMissFull(U32 id) { requested.push_back(id); }
    Entry* getCacheEntry(U32 id, bool valid_only) {
        assert(!valid_only);
        ++cacheLookups;
        auto it = entries.find(id);
        return it == entries.end() ? nullptr : &it->second;
    }
};
struct LLViewerObject {
    LLViewerRegion* region;
    LLUUID id;
    U32 local_id;
    bool avatar = false;
    const LLViewerObject* parent = nullptr;
    LLViewerRegion* getRegion() const { return region; }
    U32 getLocalID() const { return local_id; }
    LLUUID getID() const { return id; }
    bool isDead() const { return false; }
    bool isAttachment() const { return !avatar; }
    bool isHUDAttachment() const { return false; }
    bool isAvatar() const { return avatar; }
    void afterReparent() {}
    bool isOrphaned() const { return !parent; }
    const LLViewerObject* getParent() const { return parent; }
    void addChild(LLViewerObject* childp);
};
void LLViewerObject::addChild(LLViewerObject* childp) {
    childp->parent = this;
""" + reparent + r"""
}
""" + wearer + r"""
struct Agent {
    LLViewerRegion* region = nullptr;
    LLViewerRegion* getRegion() const { return region; }
} gAgent;
struct ObjectList {
    std::map<int, LLViewerObject*> roots;
    LLViewerObject* findObject(LLUUID id) const {
        auto it = roots.find(id.id);
        return it == roots.end() ? nullptr : it->second;
    }
    void getUUIDFromLocal(LLUUID& id, U32 local, U32, U32) const {
        if (local == 20) id = {1}; // announced before the recovery tick
    }
    bool isAttachmentBlocked(LLUUID, bool) const { return false; }
} gObjectList;
struct Session {
    using Clock = std::chrono::steady_clock;
""" + members + r"""
} state, *session = &state;
namespace LLAttachmentDelivery {
""" + enqueue + r"""
}
using namespace LLAttachmentDelivery;
""" + orphans + test)

    def test_unknown_wearers_do_not_block_child_recovery(self):
        self.compile_child_recovery(r"""
int main() {
    LLViewerRegion region;
    LLViewerObject orphan{&region, {1}, 10}, visible{&region, {2}, 20};
    LLViewerObject friend_avatar{&region, {3}, 30, true}, late_avatar{&region, {4}, 40, true};
    gAgent.region = &region;
    gObjectList.roots = {{1, &orphan}, {2, &visible}};
    friend_avatar.addChild(&visible);
    auto now = Session::Clock::now();

    // A filtered avatar may never arrive. Its children must not starve a visible friend.
    for (U32 id = 1000; id < 1256; ++id) region.mOrphanMap[10].push_back(id);
    region.findOrphans(orphan);
    if (state.checkChildren(region, now)) region.retryDeferredAttachmentOrphans();
    region.mOrphanMap[20] = {2000};
    region.findOrphans(visible);
    state.checkChildren(region, now + std::chrono::seconds(1));
    assert((region.requested == std::vector<U32>{2000}));
    assert(state.deferredChildren.empty() && region.mOrphanMap.at(10).size() == 256);

    // A late wearer still recovers its children, excluding any killed while waiting.
    forgetCachedChild(region, 1000);
    const auto lookups = region.cacheLookups;
    if (state.checkChildren(region, now + std::chrono::seconds(60))) region.retryDeferredAttachmentOrphans();
    assert(region.requested.size() == 1 && state.deferredChildren.empty());
    assert(region.cacheLookups == lookups); // no periodic sweep of the orphan's children
    late_avatar.addChild(&orphan);
    assert(region.mOrphanMap.empty() && state.deferredChildren.size() == 255);
    state.checkChildren(region, now + std::chrono::seconds(61));
    assert((region.requested == std::vector<U32>{2000, 1001, 1002, 1003, 1004}));
    for (int tick = 62; tick <= 210; ++tick)
        state.checkChildren(region, now + std::chrono::seconds(tick));
    assert(state.deferredChildren.empty() && region.requested.size() == 256);
    for (U32 i = 1; i < 256; ++i) assert(region.requested[i] == 1000 + i);
}
""")

    def test_known_missing_children_use_bounded_requests(self):
        self.compile_child_recovery(r"""
int main() {
    LLViewerRegion region;
    LLViewerObject root{&region, {1}, 10};
    LLViewerObject wearer{&region, {2}, 20, true}, other_wearer{&region, {3}, 30, true};
    root.parent = &other_wearer;
    gAgent.region = &region;
    gObjectList.roots = {{1, &root}};
    recoverCachedChild(root, 19); // associated with another wearer before flush
    root.parent = &wearer;
    for (U32 id = 20; id <= 26; ++id) assert(recoverCachedChild(root, id));
    assert(recoverCachedChild(root, 21)); // duplicate
    forgetCachedChild(region, 22); // explicit kill without a cache entry
    region.entries[23].valid = false;
    region.entries[24].parent = 12;
    region.entries[25].available = true;
    auto now = Session::Clock::now();
    state.checkChildren(region, now);
    assert((region.requested == std::vector<U32>{21, 26}));
    assert(state.deferredChildren.empty());
    recoverCachedChild(root, 21);
    state.checkChildren(region, now + std::chrono::seconds(1));
    assert(region.requested.size() == 2);

    // Discover a missing child before its root has been attached to an avatar.
    root.parent = nullptr;
    region.mOrphanMap[10] = {100, 101};
    region.findOrphans(root);
    state.checkChildren(region, now + std::chrono::seconds(2));
    assert(region.requested.size() == 2 && state.deferredChildren.empty());
    assert((region.mOrphanMap.at(10) == std::vector<U32>{100, 101}));
    forgetCachedChild(region, 100);
    wearer.addChild(&root);
    state.checkChildren(region, now + std::chrono::seconds(3));
    assert((region.requested == std::vector<U32>{21, 26, 101}));
    state.clearChildRequests();
    region.requested.clear();

    // Fill the pending limit and then the deferred queue.
    for (U32 id = 200; id < 520; ++id)
    {
        assert(recoverCachedChild(root, id));
        if (id < 264 && id % 4 == 3)
            state.checkChildren(region, now + std::chrono::seconds(5 + (id - 200) / 4));
    }
    assert(state.childMisses.size() == 64 && state.deferredChildren.size() == 256);
    region.mOrphanMap[10] = {520, 520, 521};
    region.findOrphans(root);
    assert(region.mOrphanMap.at(10).size() == 3);
    forgetCachedChild(region, 521); // a kill also cancels an overflow candidate
    assert(!state.checkChildren(region, now + std::chrono::seconds(21)));
    assert(region.requested.size() == 64 && region.mOrphanMap.at(10).size() == 2);

    // Once pending capacity opens, another batch drains the deferred queue
    // and the remaining orphan advances into it only once.
    assert(state.checkChildren(region, now + std::chrono::seconds(60)));
    region.retryDeferredAttachmentOrphans();
    assert(region.mOrphanMap.empty() && state.deferredChildren.contains(520));
    assert(state.deferredChildren.size() == 253 && region.requested.size() == 68);
    now += std::chrono::seconds(60);
    for (int tick = 1; tick <= 150; ++tick)
        state.checkChildren(region, now + std::chrono::seconds(tick));
    assert(region.requested.size() == 321 && region.requested.back() == 520);
    assert(state.deferredChildren.empty());

    // Departing the region clears both forms of deferred tracking.
    for (U32 id = 600; id < 856; ++id) assert(recoverCachedChild(root, id));
    region.mOrphanMap[10] = {856};
    region.findOrphans(root);
    assert(region.mOrphanMap.contains(10));
    gAgent.region = nullptr;
    state.checkChildren(region, now + std::chrono::seconds(151));
    assert(region.mOrphanMap.empty() && state.deferredChildren.empty() && state.childMisses.empty());
}
""")



if __name__ == "__main__":
    unittest.main()
