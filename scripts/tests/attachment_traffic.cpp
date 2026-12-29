// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../indra/newview/llattachmenttraffic.h"

#include <cassert>
#include <chrono>
#include <iostream>
#include <memory>

using namespace LLAttachmentTraffic;

namespace
{
constexpr std::uint8_t first[16] = {1};
constexpr std::uint8_t second[16] = {2};

void verify(const Totals& t, const Pending& p)
{
    assert(t.opened == t.replies + t.before_send + t.killed + t.ambiguous + p.unsent + p.unanswered);
    assert(t.attempts == t.sent + t.refused + t.failed);
    assert(t.target_attempts == t.target_sent + t.target_refused + t.target_failed);
    assert(t.target_started == t.target_replies + t.target_killed + t.target_ambiguous + p.target_unanswered);
    assert(t.target_attempts <= t.attempts && t.target_sent <= t.sent && t.target_replies <= t.replies);
    assert(p.target_unanswered <= p.unanswered && p.oldest_target_ms <= p.oldest_unanswered_ms);
}

void throughput()
{
    Volume v;
    v.add(Route::Ordinary, 7, 1000, 0);
    v.add(Route::Compressed, 9, 350, 99);
    v.add(Route::Cached, 21, 100, 100);
    assert(v.ordinary.messages == 1 && v.ordinary.blocks == 7 && v.ordinary.bytes == 1000);
    assert(v.compressed.messages == 1 && v.compressed.blocks == 9 && v.compressed.bytes == 350);
    assert(v.cached.messages == 1 && v.cached.blocks == 21 && v.cached.bytes == 100);
    assert(v.peak_bytes == 1350 && v.peak_blocks == 21);
    v.nextWindow();
    assert(v.peak_bytes == 0 && v.peak_blocks == 0);
    v.add(Route::Cached, 4, 88, 101);
    assert(v.peak_bytes == 88 && v.peak_blocks == 4);
    assert(v.cached.messages == 2 && v.cached.bytes == 188 && v.cached.blocks == 25);
    // Same volume, different burst cost. Crossing 4 GiB must not wrap.
    Volume spread, burst;
    spread.ordinary.bytes = burst.ordinary.bytes = UINT32_MAX;
    for (Word i = 0; i < 2048; ++i)
    {
        spread.add(Route::Ordinary, 8, 1200, i);
        burst.add(Route::Ordinary, 8, 1200, i / 32);
    }
    assert(spread.ordinary.blocks == 16384 && spread.ordinary.blocks == burst.ordinary.blocks);
    assert(spread.ordinary.bytes > UINT32_MAX && spread.ordinary.bytes == burst.ordinary.bytes);
    assert(spread.peak_blocks == 800 && burst.peak_blocks == 16384);
    assert(spread.peak_bytes == 120000 && burst.peak_bytes == 2457600);
}

void targeted()
{
    Ledger<32> ledger;
    Totals t{1};
    ledger.miss(t, 1, Miss::Forced, 0, 10);
    ledger.request(t, 1, Send::Refused, 11, true);
    ledger.request(t, 1, Send::Failed, 12, true);
    assert(t.target_attempts == 2 && t.target_refused == 1 && t.target_failed == 1 && t.target_started == 0);
    ledger.request(t, 1, Send::Sent, 13, true);
    ledger.request(t, 1, Send::Sent, 17, false);
    ledger.observe(t, 1, first, Route::Cached, 1, 21);
    ledger.miss(t, 2, Miss::Missing, 1, 22);
    ledger.request(t, 2, Send::Sent, 23, false);
    ledger.request(t, 2, Send::Sent, 24, true);
    auto p = ledger.inspect(t, 25);
    assert(p.unanswered == 2 && p.target_unanswered == 1 && p.oldest_target_ms == 12);
    assert(t.target_sent == 2 && t.target_started == 1);
    verify(t, p);
    ledger.observe(t, 2, second, Route::Ordinary, 2, 26);
    assert(t.replies == 1 && !t.target_replies);
    ledger.observe(t, 1, first, Route::Compressed, 3, 30);
    assert(t.replies == 2 && t.target_replies == 1 && t.target_reply_ms == 17);
    ledger.miss(t, 1, Miss::Forced, 0, 31);
    ledger.request(t, 1, Send::Sent, 32, true);
    ledger.observe(t, 1, second, Route::Ordinary, 4, 33);
    ledger.miss(t, 2, Miss::Forced, 0, 34);
    ledger.request(t, 2, Send::Sent, 35, true);
    ledger.kill(t, 2, 5);
    assert(t.target_ambiguous == 1 && t.target_killed == 1 && t.target_replies == 1);
    verify(t, ledger.inspect(t, 36));
}

void requests()
{
    Ledger<32> ledger;
    Totals t{1};
    ledger.miss(t, 7, Miss::CRC, 10, 100);
    ledger.miss(t, 7, Miss::Missing, 11, 130);
    ledger.request(t, 7, dispatchResult(false, false), 140);
    ledger.request(t, 7, dispatchResult(true, true), 145);
    auto p = ledger.inspect(t, 150);
    assert(t.crc == 1 && t.missing == 1 && t.repeats == 1 && t.refused == 1 && t.failed == 1);
    assert(p.unsent == 1 && p.oldest_unsent_ms == 50 && !p.unanswered);
    verify(t, p);
    ledger.request(t, 7, dispatchResult(true, false), 160);
    ledger.request(t, 7, Send::Sent, 180);
    ledger.observe(t, 7, first, Route::Cached, 12, 185);
    ledger.observe(t, 7, second, Route::Ordinary, 9, 190);
    ledger.observe(t, 7, nullptr, Route::Compressed, 18, 191);
    p = ledger.inspect(t, 200);
    assert(p.unanswered == 1 && p.oldest_unanswered_ms == 40 && t.requested == 1);
    assert(t.sent == 2 && t.max_queue_ms == 60 && t.cache_followup == 1 && t.new_cached == 1);
    assert(t.unknown_compressed == 1 && t.stale == 1 && !t.reused);
    verify(t, p);
    ledger.observe(t, 7, first, Route::Compressed, 13, 210);
    ledger.observe(t, 7, first, Route::Ordinary, 14, 220);
    assert(t.replies == 1 && t.compressed_replies == 1 && t.max_reply_ms == 50 && t.reply_ms == 50);
    assert(t.new_compressed == 1 && t.new_ordinary == 0 && t.compressed == 2 && t.ordinary == 2);
    ledger.miss(t, 8, Miss::Forced, 999, 300);
    ledger.observe(t, 8, first, Route::Ordinary, 15, 310);
    ledger.request(t, 8, Send::Sent, 311);
    assert(t.forced == 1 && t.before_send == 1 && t.unmatched == 1 && t.new_ordinary == 1);
    ledger.observe(t, 0, first, Route::Ordinary, 16, 320);
    ledger.observe(t, 8, nullptr, Route::Cached, 17, 330);
    assert(t.unknown_cache == 1 && t.unknown_full == 1);
    verify(t, ledger.inspect(t, 450));
}

void lifetime()
{
    Ledger<16> ledger;
    Totals a{1}, b{2};
    ledger.miss(a, 7, Miss::CRC, 0xfffffe, 100);
    ledger.request(a, 7, Send::Sent, 105);
    ledger.observe(b, 7, second, Route::Ordinary, 1, 106);
    ledger.kill(a, 7, 0xfffffd);
    ledger.observe(a, 7, first, Route::Ordinary, 0, 110);
    assert(a.stale == 1 && a.replies == 1 && !a.killed && !b.replies);
    ledger.miss(a, 7, Miss::CRC, 1, 120);
    ledger.request(a, 7, Send::Sent, 125);
    ledger.observe(a, 7, second, Route::Ordinary, 2, 130);
    assert(a.reused == 1 && a.ambiguous == 1 && a.replies == 1);
    ledger.miss(a, 8, Miss::Missing, 3, 140);
    ledger.kill(a, 8, 4);
    ledger.request(a, 8, Send::Sent, 145);
    ledger.observe(a, 8, first, Route::Compressed, 3, 150);
    assert(a.stale == 2 && a.killed == 1 && a.unmatched == 1 && !a.new_compressed);
    ledger.miss(a, 8, Miss::Missing, 5, 151);
    ledger.request(a, 8, Send::Sent, 155);
    ledger.observe(a, 8, second, Route::Compressed, 6, 160);
    assert(a.replies == 2 && a.reply_ms == 10 && a.new_compressed == 1);
    verify(a, ledger.inspect(a, 170));
    verify(b, ledger.inspect(b, 170));
}

void saturation()
{
    // Both lifetime/local combinations hash to the same home slot. Removing
    // the first must preserve the second, even when the slot is reused.
    Ledger<2> ledger;
    Totals a{1}, b{2}, replacement{3};
    ledger.miss(a, 16, Miss::Missing, 10, 1);
    ledger.miss(b, 17, Miss::CRC, 20, 1);
    ledger.request(b, 17, Send::Sent, 10);
    ledger.miss(a, 18, Miss::Missing, 30, 12);
    assert(a.overflow == 1 && a.opened == 1);
    const auto expired = ledger.inspect(a, 16, true);
    assert(expired.unsent == 1 && expired.oldest_unsent_ms == 15);
    verify(a, expired);
    ledger.observe(b, 17, second, Route::Ordinary, 21, 20);
    assert(b.replies == 1 && !b.overflow);
    ledger.observe(replacement, 16, first, Route::Compressed, 1, 22);
    assert(!replacement.replies && replacement.new_compressed == 1 && !replacement.overflow);
    verify(b, ledger.inspect(b, 24));
    verify(replacement, ledger.inspect(replacement, 24));
}

void cost()
{
    using Clock = std::chrono::steady_clock;
    auto ledger = std::make_unique<Ledger<65536>>();
    Totals t{1};
    constexpr Word batches = 1000;
    auto start = Clock::now();
    for (Word i = 0; i < batches; ++i)
        for (Word j = 1; j <= 400; ++j)
            ledger->observe(t, j, first, Route::Ordinary, i, i);
    auto stop = Clock::now();
    assert(t.ordinary == 400 * batches && t.new_ordinary == 400 && !t.overflow);
    std::cout << "traffic table bytes " << sizeof(*ledger) << ", mean us per 400 observations "
              << std::chrono::duration<double, std::micro>(stop - start).count() / batches << '\n';
}
}

int main()
{
    throughput();
    targeted();
    requests();
    lifetime();
    saturation();
    cost();
    std::cout << "attachment traffic tests passed\n";
}
