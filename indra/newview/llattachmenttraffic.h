// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

class LLUUID;
class LLViewerRegion;

namespace LLAttachmentTraffic
{
using Word = std::uint32_t;
enum class Route { Ordinary, Compressed, Cached };
enum class Miss { Missing, CRC, Forced };
enum class Send { Sent, Refused, Failed };
enum class Interest { Default, Surround, Reset };

// Both instrumented messages are UDP templates. The region and agent send
// wrappers return void. Count the synchronous UDP attempt and socket result,
// never infer delivery to a peer from the returned packet length.
inline Send dispatchResult(bool attempted, bool failed)
{
    return failed ? Send::Failed : attempted ? Send::Sent : Send::Refused;
}

void start();
void report(Word second, bool finish);
Word regionAlias(LLViewerRegion* region);
void leave(LLViewerRegion* region);
void unknown(Word blocks);
void message(LLViewerRegion* region, Route route, Word blocks, Word bytes);
void full(LLViewerRegion* region, Word local, const LLUUID* id, bool compressed);
void cached(LLViewerRegion* region, Word local, const LLUUID* id);
void miss(LLViewerRegion* region, Word local, Miss kind);
void selection(LLViewerRegion* region, Word selected, Word added);
void sent(LLViewerRegion* region, const Word* locals, Word count, Send result, Word targeted);
void interest(LLViewerRegion* region, Interest mode, bool submitted);
void kill(LLViewerRegion* region, Word local);
void camera(LLViewerRegion* region, float far_distance, float movement, Send result);

// Measure once per object message, before decode can skip any of its
// blocks. A cached notice is included even if its identity cannot be read.
// The peaks describe fixed 100 ms bins of viewer dispatch time, split at
// report boundaries. These are not arrival times at the network adapter.
struct Volume
{
    struct Stream
    {
        std::uint64_t messages = 0, blocks = 0, bytes = 0;
    };
    Stream ordinary, compressed, cached;
    Word bin = 0, bin_bytes = 0, bin_blocks = 0;
    Word peak_bytes = 0, peak_blocks = 0;

    void add(Route route, Word blocks, Word bytes, Word ms)
    {
        auto& stream = route == Route::Cached ? cached : route == Route::Compressed ? compressed : ordinary;
        ++stream.messages;
        stream.blocks += blocks;
        stream.bytes += bytes;
        if (ms / 100u != bin)
        {
            bin = ms / 100u;
            bin_bytes = bin_blocks = 0;
        }
        bin_bytes += bytes;
        bin_blocks += blocks;
        peak_bytes = std::max(peak_bytes, bin_bytes);
        peak_blocks = std::max(peak_blocks, bin_blocks);
    }

    void nextWindow()
    {
        peak_bytes = peak_blocks = bin_bytes = bin_blocks = 0;
    }
};

// One viewer-thread observer. Match only within a region lifetime. An update
// following a request is a candidate reply, never proof the request caused it.
// All counts are cumulative except the gauges returned by inspect().
struct Totals
{
    Word alias = 0;
    Word ordinary = 0, compressed = 0, cached = 0;
    Word new_ordinary = 0, new_compressed = 0, new_cached = 0;
    Word unknown_full = 0, unknown_compressed = 0, unknown_cache = 0;
    Word missing = 0, crc = 0, forced = 0, repeats = 0;
    Word attempts = 0, refused = 0, failed = 0, sent = 0, unmatched = 0;
    Word opened = 0, requested = 0, replies = 0, compressed_replies = 0;
    Word before_send = 0, cache_followup = 0, killed = 0, ambiguous = 0;
    Word stale = 0, reused = 0, overflow = 0, invalid_local = 0;
    Word max_queue_ms = 0, max_reply_ms = 0;
    std::uint64_t reply_ms = 0;
    // Chosen IDs already present in the ordinary queue add no traffic.
    // Added IDs are a subset of forced. Match follow-ups to the first
    // outstanding successful dispatch only, even when requests overlap.
    Word target_selected = 0, target_added = 0;
    Word target_attempts = 0, target_sent = 0, target_refused = 0, target_failed = 0;
    Word target_started = 0, target_replies = 0, target_killed = 0, target_ambiguous = 0;
    std::uint64_t target_reply_ms = 0;
};

struct Pending
{
    Word unsent = 0, unanswered = 0;
    Word oldest_unsent_ms = 0, oldest_unanswered_ms = 0;
    Word target_unanswered = 0, oldest_target_ms = 0;
};

template<std::size_t Capacity>
class Ledger
{
    static_assert(Capacity && (Capacity & (Capacity - 1)) == 0);
    enum class Phase : std::uint8_t { Idle, Queued, Sent, TargetSent };
    struct Slot
    {
        Word alias = 0, local = 0, packet = 0;
        Word opened_ms = 0, sent_ms = 0;
        std::array<std::uint8_t, 16> identity{};
        Phase phase = Phase::Idle;
        bool ordered = false, identified = false, seen_full = false;
    };
    std::array<Slot, Capacity> slots{};

    Slot* find(Totals& t, Word local)
    {
        if (!local)
        {
            ++t.invalid_local;
            return nullptr;
        }
        // Double hashing with an odd stride. A departed region leaves holes.
        // Never evict another live ID or let overload alias two observations.
        const Word hash = (local ^ (t.alias * 0x9e3779b9u)) * 0x85ebca6bu;
        const Word stride = (hash >> 16) | 1u;
        Slot* free_slot = nullptr;
        for (Word i = 0; i < 32 && i < Capacity; ++i)
        {
            Slot& slot = slots[(hash + i * stride) & (Capacity - 1)];
            if (slot.alias == t.alias && slot.local == local) return &slot;
            if (!slot.alias && !free_slot) free_slot = &slot;
            if (!slot.local) break;
        }
        if (!free_slot)
        {
            ++t.overflow;
            return nullptr;
        }
        *free_slot = Slot{};
        free_slot->alias = t.alias;
        free_slot->local = local;
        return free_slot;
    }

    // Follow the viewer's 24-bit packet numbering and 64K reorder window.
    // Equal sequence numbers cannot establish a second, newer observation.
    static bool advance(Totals& t, Slot& slot, Word packet)
    {
        if (slot.ordered && ((slot.packet - packet) & 0x00ffffffu) < 65536u)
        {
            ++t.stale;
            return false;
        }
        slot.ordered = true;
        slot.packet = packet;
        return true;
    }

public:
    void miss(Totals& t, Word local, Miss kind, Word packet, Word ms)
    {
        if (kind == Miss::CRC) ++t.crc;
        else if (kind == Miss::Missing) ++t.missing;
        else ++t.forced;
        Slot* s = find(t, local);
        if (!s) return;
        // A forced refresh can originate outside a message handler. Its
        // current receive sequence has no bearing on the requested object.
        if (kind != Miss::Forced) advance(t, *s, packet);
        if (s->phase != Phase::Idle)
        {
            ++t.repeats;
            return;
        }
        ++t.opened;
        s->phase = Phase::Queued;
        s->opened_ms = ms;
    }

    void request(Totals& t, Word local, Send result, Word ms, bool targeted = false)
    {
        if (targeted)
        {
            ++t.target_attempts;
            if (result == Send::Sent) ++t.target_sent;
            else if (result == Send::Refused) ++t.target_refused;
            else ++t.target_failed;
        }
        ++t.attempts;
        if (result == Send::Refused) { ++t.refused; return; }
        if (result == Send::Failed) { ++t.failed; return; }
        ++t.sent;
        Slot* s = find(t, local);
        if (!s || s->phase == Phase::Idle) { ++t.unmatched; return; }
        if (s->phase != Phase::Queued) return;
        if (targeted) ++t.target_started;
        s->phase = targeted ? Phase::TargetSent : Phase::Sent;
        s->sent_ms = ms;
        ++t.requested;
        t.max_queue_ms = std::max(t.max_queue_ms, ms - s->opened_ms);
    }

    void observe(Totals& t, Word local, const std::uint8_t* id, Route route, Word packet, Word ms)
    {
        const bool cache = route == Route::Cached;
        const bool compressed = route == Route::Compressed;
        ++(cache ? t.cached : compressed ? t.compressed : t.ordinary);
        if (!local || !id)
        {
            ++(cache ? t.unknown_cache : compressed ? t.unknown_compressed : t.unknown_full);
            return;
        }
        Slot* s = find(t, local);
        if (!s || !advance(t, *s, packet)) return;
        if (s->identified && std::memcmp(s->identity.data(), id, s->identity.size()) != 0)
        {
            ++t.reused;
            // Another occupant might be the new object requested by a CRC
            // miss. There is no transaction ID to prove which lifetime answered.
            if (s->phase != Phase::Idle) ++t.ambiguous;
            if (s->phase == Phase::TargetSent) ++t.target_ambiguous;
            s->phase = Phase::Idle;
            s->identified = s->seen_full = false;
        }
        if (!s->identified)
        {
            std::memcpy(s->identity.data(), id, s->identity.size());
            s->identified = true;
            if (cache) ++t.new_cached;
        }
        if (cache)
        {
            if (s->phase != Phase::Idle) ++t.cache_followup;
            return; // A CRC hit is not a full network update.
        }
        if (!s->seen_full)
        {
            ++(compressed ? t.new_compressed : t.new_ordinary);
            s->seen_full = true;
        }
        if (s->phase == Phase::Sent || s->phase == Phase::TargetSent)
        {
            ++t.replies;
            if (compressed) ++t.compressed_replies;
            const Word delay = ms - s->sent_ms;
            if (s->phase == Phase::TargetSent)
            {
                ++t.target_replies;
                t.target_reply_ms += delay;
            }
            t.reply_ms += delay;
            t.max_reply_ms = std::max(t.max_reply_ms, delay);
        }
        else if (s->phase == Phase::Queued) ++t.before_send;
        s->phase = Phase::Idle;
    }

    void kill(Totals& t, Word local, Word packet)
    {
        Slot* s = find(t, local);
        if (!s || !advance(t, *s, packet)) return;
        if (s->phase != Phase::Idle) ++t.killed;
        if (s->phase == Phase::TargetSent) ++t.target_killed;
        s->phase = Phase::Idle;
        s->identified = s->seen_full = false;
    }

    Pending inspect(const Totals& t, Word ms, bool leave = false)
    {
        Pending p;
        if (!leave && t.opened == t.replies + t.before_send + t.killed + t.ambiguous) return p;
        for (auto& s : slots)
        {
            if (s.alias != t.alias) continue;
            if (s.phase == Phase::Sent || s.phase == Phase::TargetSent)
            {
                ++p.unanswered;
                p.oldest_unanswered_ms = std::max(p.oldest_unanswered_ms, ms - s.sent_ms);
                if (s.phase == Phase::TargetSent)
                {
                    ++p.target_unanswered;
                    p.oldest_target_ms = std::max(p.oldest_target_ms, ms - s.sent_ms);
                }
            }
            else if (s.phase == Phase::Queued)
            {
                ++p.unsent;
                p.oldest_unsent_ms = std::max(p.oldest_unsent_ms, ms - s.opened_ms);
            }
            if (leave) s.alias = 0;
        }
        return p;
    }
};
}
