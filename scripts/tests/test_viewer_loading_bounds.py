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

    def test_known_missing_children_use_bounded_requests(self):
        members = section("indra/newview/llattachmentdelivery.cpp", "    struct ChildMiss",
                          "    // Check delivery against the live scene.")
        enqueue = section("indra/newview/llattachmentdelivery.cpp", "void recoverCachedChild(",
                          "void leaveRegion(")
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
    bool notNull() const { return id != 0; }
    bool operator==(const LLUUID&) const = default;
};
struct LLViewerRegion {
    struct Entry {
        bool valid = true, available = false;
        U32 parent = 10;
        bool isValid() const { return valid; }
        U32 getParentID() const { return parent; }
        bool getEntry() { return available; }
    };
    std::map<U32, Entry> entries;
    std::vector<U32> requested;
    bool isAlive() const { return true; }
    const LLViewerRegion& getHost() const { return *this; }
    U32 getAddress() const { return 0; }
    U32 getPort() const { return 0; }
    void addCacheMissFull(U32 id) { requested.push_back(id); }
    Entry* getCacheEntry(U32 id, bool valid_only) {
        assert(!valid_only);
        auto it = entries.find(id);
        return it == entries.end() ? nullptr : &it->second;
    }
};
struct LLViewerObject {
    LLViewerRegion* region;
    LLUUID id{1};
    LLViewerRegion* getRegion() const { return region; }
    U32 getLocalID() const { return 10; }
    LLUUID getID() const { return id; }
};
LLViewerObject* current_wearer;
const LLViewerObject* attachmentWearer(const LLViewerObject&) { return current_wearer; }
struct Agent {
    LLViewerRegion* region = nullptr;
    LLViewerRegion* getRegion() const { return region; }
} gAgent;
struct ObjectList {
    LLViewerObject* root = nullptr;
    LLViewerObject* findObject(LLUUID id) const { return id.id == 1 ? root : nullptr; }
    void getUUIDFromLocal(LLUUID& id, U32 local, U32, U32) const {
        if (local == 20) id = {1}; // announced before the recovery tick
    }
    bool isAttachmentBlocked(LLUUID, bool) const { return false; }
} gObjectList;
struct Session {
    using Clock = std::chrono::steady_clock;
""" + members + r"""
} state, *session = &state;
""" + enqueue + r"""
int main() {
    LLViewerRegion region;
    LLViewerObject root{&region};
    LLViewerObject wearer{&region, {2}}, other_wearer{&region, {3}};
    current_wearer = &other_wearer;
    gAgent.region = &region;
    gObjectList.root = &root;
    recoverCachedChild(root, 19); // associated with another wearer before flush
    current_wearer = &wearer;
    for (U32 id = 20; id < 90; ++id) recoverCachedChild(root, id);
    assert(state.childMisses.size() == 64);
    recoverCachedChild(root, 21); // duplicate
    forgetCachedChild(region, 22); // explicit kill without a cache entry
    region.entries[23].valid = false;
    region.entries[24].parent = 12;
    region.entries[25].available = true;
    auto now = Session::Clock::now();
    state.checkChildren(region, now);
    assert((region.requested == std::vector<U32>{21, 26, 27, 28}));
    state.checkChildren(region, now + std::chrono::milliseconds(500));
    assert(region.requested.size() == 4);
    state.checkChildren(region, now + std::chrono::seconds(1));
    assert((region.requested == std::vector<U32>{21, 26, 27, 28, 29, 30, 31, 32}));
    gAgent.region = nullptr;
    state.checkChildren(region, now + std::chrono::seconds(2));
    assert(state.childMisses.empty() && region.requested.size() == 8);
}
""")



if __name__ == "__main__":
    unittest.main()
