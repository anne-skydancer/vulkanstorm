// SPDX-License-Identifier: GPL-3.0-or-later
#include "llviewerprecompiledheaders.h"

#include "llattachmenttraffic.h"
#include "llthread.h"
#include "lluuid.h"
#include "message.h"

#include <chrono>
#include <memory>

namespace LLAttachmentTraffic
{
namespace
{
using Clock = std::chrono::steady_clock;

struct Region
{
    LLViewerRegion* key = nullptr;
    Totals counts;
    Volume volume;
    Word interest_default = 0, interest_360 = 0, interest_reset = 0, interest_refused = 0;
    Word camera_sent = 0, camera_refused = 0, camera_failed = 0;
    float far_distance = 0, far_min = 0, far_max = 0;
    double movement = 0;
};

struct Session
{
    Ledger<65536> ledger;
    std::array<Region, 32> regions{};
    Word next_alias = 0, last_camera = 0, unknown_region = 0, region_overflow = 0;
    Clock::time_point epoch = Clock::now();

    Word elapsed() const
    {
        return static_cast<Word>(std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now() - epoch).count());
    }

    Region* get(LLViewerRegion* key)
    {
        if (!key) return nullptr;
        Region* available = nullptr;
        for (auto& r : regions)
        {
            if (r.key == key) return &r;
            if (!available && !r.key) available = &r;
        }
        if (!available)
        {
            ++region_overflow;
            return nullptr;
        }
        available->key = key;
        available->counts.alias = ++next_alias;
        return available;
    }

    void emit(Region& r, Word second, bool finish, bool leaving)
    {
        const auto& t = r.counts;
        const auto& v = r.volume;
        const Pending p = ledger.inspect(t, elapsed(), leaving);
        LL_INFOS("AttachmentDelivery") << "traffic second=" << second
            << " region=" << t.alias << " finish=" << static_cast<Word>(finish)
            << " leave=" << static_cast<Word>(leaving)
            << " ordinary=" << t.ordinary << " compressed=" << t.compressed << " cached=" << t.cached
            << " new_ordinary=" << t.new_ordinary << " new_compressed=" << t.new_compressed
            << " new_cached=" << t.new_cached << " unknown_full=" << t.unknown_full
            << " unknown_compressed=" << t.unknown_compressed << " unknown_cache=" << t.unknown_cache
            << " missing=" << t.missing << " crc=" << t.crc << " forced=" << t.forced
            << " repeats=" << t.repeats << " opened=" << t.opened
            << " attempts=" << t.attempts << " sent=" << t.sent << " refused=" << t.refused
            << " failed=" << t.failed << " unmatched=" << t.unmatched << " requested=" << t.requested
            << " replies=" << t.replies << " compressed_replies=" << t.compressed_replies
            << " before_send=" << t.before_send << " cache_followup=" << t.cache_followup
            << " killed=" << t.killed << " ambiguous=" << t.ambiguous
            << " unsent=" << p.unsent << " unanswered=" << p.unanswered
            << " oldest_unsent_ms=" << p.oldest_unsent_ms
            << " oldest_unanswered_ms=" << p.oldest_unanswered_ms
            << " max_queue_ms=" << t.max_queue_ms << " max_reply_ms=" << t.max_reply_ms
            << " reply_ms=" << t.reply_ms << " stale=" << t.stale << " reused=" << t.reused
            << " overflow=" << t.overflow << " invalid_local=" << t.invalid_local
            << " camera_sent=" << r.camera_sent << " camera_refused=" << r.camera_refused
            << " camera_failed=" << r.camera_failed << " far_m=" << r.far_distance
            << " far_min_m=" << r.far_min << " far_max_m=" << r.far_max
            << " movement_m=" << r.movement
            << " msg_ordinary=" << v.ordinary.messages << " msg_compressed=" << v.compressed.messages
            << " msg_cached=" << v.cached.messages
            << " blocks_ordinary=" << v.ordinary.blocks << " blocks_compressed=" << v.compressed.blocks
            << " blocks_cached=" << v.cached.blocks
            << " bytes_ordinary=" << v.ordinary.bytes << " bytes_compressed=" << v.compressed.bytes
            << " bytes_cached=" << v.cached.bytes
            << " peak_100ms_bytes=" << v.peak_bytes << " peak_100ms_blocks=" << v.peak_blocks
            << " target_selected=" << t.target_selected << " target_added=" << t.target_added
            << " target_attempts=" << t.target_attempts << " target_sent=" << t.target_sent
            << " target_refused=" << t.target_refused << " target_failed=" << t.target_failed
            << " target_started=" << t.target_started << " target_replies=" << t.target_replies
            << " target_reply_ms=" << t.target_reply_ms << " target_killed=" << t.target_killed
            << " target_ambiguous=" << t.target_ambiguous << " target_unanswered=" << p.target_unanswered
            << " oldest_target_ms=" << p.oldest_target_ms
            << " interest_360=" << r.interest_360 << " interest_default=" << r.interest_default
            << " interest_reset=" << r.interest_reset << " interest_refused=" << r.interest_refused << LL_ENDL;
        r.volume.nextWindow();
    }
};
static_assert(sizeof(Session) <= 3 * 1024 * 1024);
std::unique_ptr<Session> session;

Region* current(LLViewerRegion* region)
{
    return on_main_thread() && session ? session->get(region) : nullptr;
}

void observe(LLViewerRegion* region, Word local, const LLUUID* id, Route route)
{
    static_assert(sizeof(LLUUID::mData) == 16);
    if (auto* r = current(region))
        session->ledger.observe(r->counts, local, id && id->notNull() ? id->mData : nullptr,
                                route, gMessageSystem->getCurrentRecvPacketID(), session->elapsed());
}
}

void start()
{
    session = std::make_unique<Session>();
}

void report(Word second, bool finish)
{
    if (!session) return;
    for (auto& r : session->regions)
        if (r.key) session->emit(r, second, finish, false);
    if (session->unknown_region || session->region_overflow)
        LL_INFOS("AttachmentDelivery") << "traffic second=" << second << " region=0"
            << " finish=" << static_cast<Word>(finish)
            << " unknown_region=" << session->unknown_region
            << " region_overflow=" << session->region_overflow << LL_ENDL;
    if (finish) session.reset();
}

Word regionAlias(LLViewerRegion* region)
{
    const auto* r = current(region);
    return r ? r->counts.alias : 0;
}

void leave(LLViewerRegion* region)
{
    if (!on_main_thread() || !session || !region) return;
    for (auto& r : session->regions)
    {
        if (r.key != region) continue;
        session->emit(r, session->elapsed() / 1000u, false, true);
        r = Region{};
        return;
    }
}

void unknown(Word blocks)
{
    if (on_main_thread() && session) session->unknown_region += blocks;
}

void message(LLViewerRegion* region, Route route, Word blocks, Word bytes)
{
    if (auto* r = current(region))
        r->volume.add(route, blocks, bytes, session->elapsed());
}

void full(LLViewerRegion* region, Word local, const LLUUID* id, bool compressed)
{
    observe(region, local, id, compressed ? Route::Compressed : Route::Ordinary);
}

void cached(LLViewerRegion* region, Word local, const LLUUID* id)
{
    observe(region, local, id, Route::Cached);
}

void miss(LLViewerRegion* region, Word local, Miss kind)
{
    if (auto* r = current(region))
        session->ledger.miss(r->counts, local, kind,
                             kind == Miss::Forced ? 0u : gMessageSystem->getCurrentRecvPacketID(),
                             session->elapsed());
}

void selection(LLViewerRegion* region, Word selected, Word added)
{
    if (auto* r = current(region))
    {
        r->counts.target_selected += selected;
        r->counts.target_added += added;
    }
}

void sent(LLViewerRegion* region, const Word* locals, Word count, Send result, Word targeted)
{
    if (auto* r = current(region))
    {
        const Word ms = session->elapsed();
        for (Word i = 0; i < count; ++i)
            session->ledger.request(r->counts, locals[i], result, ms, i >= count - targeted);
    }
}

// Count invocations of the existing capability helpers. Submission cannot
// establish server receipt, and HTTP-internal retries are not new invocations.
void interest(LLViewerRegion* region, Interest mode, bool submitted)
{
    if (auto* r = current(region))
    {
        if (mode == Interest::Surround) ++r->interest_360;
        else if (mode == Interest::Default) ++r->interest_default;
        else ++r->interest_reset;
        if (!submitted) ++r->interest_refused;
    }
}

void kill(LLViewerRegion* region, Word local)
{
    if (auto* r = current(region))
        session->ledger.kill(r->counts, local, gMessageSystem->getCurrentRecvPacketID());
}

void camera(LLViewerRegion* region, float far_distance, float movement, Send result)
{
    if (auto* r = current(region))
    {
        if (result == Send::Sent)
        {
            if (!r->camera_sent || far_distance < r->far_min) r->far_min = far_distance;
            if (!r->camera_sent || far_distance > r->far_max) r->far_max = far_distance;
            ++r->camera_sent;
            r->far_distance = far_distance;
            // Do not compare region-local camera positions across a crossing.
            if (session->last_camera == r->counts.alias) r->movement += movement;
        }
        else if (result == Send::Failed) ++r->camera_failed;
        else ++r->camera_refused;
        session->last_camera = result == Send::Sent ? r->counts.alias : 0;
    }
}
}
