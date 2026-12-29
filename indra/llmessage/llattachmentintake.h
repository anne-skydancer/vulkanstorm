// SPDX-License-Identifier: GPL-3.0-or-later
// Anonymous observations of the existing UDP path. No packet data or host addresses.
#pragma once

#include <array>
#include <cstdint>

// Filled on the reader's stack boundary, never retained across a handler call.
struct LLAttachmentDispatch
{
    bool decoded = false;
    bool handled = false;
    std::uint32_t blocks = 0;
};

struct LLAttachmentIntake
{
    using Count = std::uint64_t;
    using Word = std::uint32_t;
    // Include a cold login, a teleport and the following delivery pass.
    // Only the diagnostic sampling interval changes at this boundary.
    static constexpr Word ProfileSeconds = 2400;

    // High 12 through 16 in message_template.msg. The first message byte
    // follows the six-byte packet prefix and none of these numbers is zero.
    enum Kind : unsigned char { Full, Compressed, Cached, Terse, Kill, Other, Kinds };
    static Kind classify(const unsigned char* data, int bytes)
    {
        return bytes >= 7 && data[6] >= 12 && data[6] <= 16
            ? static_cast<Kind>(data[6] - 12) : Other;
    }

    struct Flow
    {
        Count direct = 0, drained = 0, reliable = 0, earlyAck = 0;
        Count queued = 0, overwritten = 0, popped = 0;
        Count dispatch = 0, duplicate = 0, rejected = 0;
        Count validated = 0, decoded = 0, handled = 0;
        Count blocks = 0, handledBlocks = 0, exceptions = 0, noHandler = 0;

        void complete(const LLAttachmentDispatch& result, bool threw)
        {
            decoded += result.decoded;
            blocks += result.blocks;
            handled += result.handled;
            if (result.handled) handledBlocks += result.blocks;
            else ++rejected;
            if (threw) ++exceptions;
            else if (result.decoded && !result.handled) ++noHandler;
        }
    };
    std::array<Flow, Kinds> flow{};
    bool fine = true;
    Count polls = 0, slowPolls = 0, stalledPolls = 0, lastPoll = 0;
    Count maxPollUs = 0, maxQueueUs = 0;
    Count unclassified = 0, preexisting = 0, queueMismatch = 0;

    void poll(Count now)
    {
        if (lastPoll)
        {
            const auto dt = now - lastPoll;
            if (dt > maxPollUs) maxPollUs = dt;
            if (dt >= 100000) ++slowPolls;
            if (dt >= 1000000) ++stalledPolls;
        }
        ++polls;
        lastPoll = now;
    }

    // Slot tags allow a late resend to fill its original hole, even after
    // many in-order packets. Account for displaced tags and untracked large
    // jumps explicitly. Never walk an unbounded interval from a wire value.
    struct Sequence
    {
        Count circuit = 0; // ephemeral local endpoint digest, never logged
        Count high = 0;
        std::array<Count, 1024> holes{};
    };
    std::array<Sequence, 16> sequences{};
    Count gaps = 0, fills = 0, untracked = 0, outside = 0, irregular = 0;

    void sequence(Count circuit, Word id, bool resent)
    {
        constexpr Word modulus = 1u << 24;
        if (!circuit || id >= modulus)
        {
            ++outside;
            return;
        }
        for (auto& s : sequences)
        {
            if (!s.circuit)
            {
                if (resent) { ++irregular; return; }
                s.circuit = circuit;
                s.high = modulus + id;
                return;
            }
            if (s.circuit != circuit) continue;
            const Word delta = (id - static_cast<Word>(s.high)) & (modulus - 1);
            if (delta && delta < modulus / 2 && !resent)
            {
                const Word skipped = delta - 1;
                gaps += skipped;
                if (skipped > 256)
                {
                    untracked += skipped;
                }
                else
                {
                    for (Word i = 1; i <= skipped; ++i)
                    {
                        const Count ticket = s.high + i;
                        auto& hole = s.holes[ticket % s.holes.size()];
                        if (hole) ++untracked;
                        hole = ticket;
                    }
                }
                s.high += delta;
            }
            else
            {
                const Count ticket = s.high - ((modulus - delta) & (modulus - 1));
                auto& hole = s.holes[ticket % s.holes.size()];
                if (hole == ticket)
                {
                    ++fills;
                    hole = 0;
                }
                else ++irregular;
            }
            return;
        }
        ++outside;
    }

    Kind packet(const unsigned char* data, int bytes, bool drained)
    {
        const Kind k = classify(data, bytes);
        auto& f = flow[k];
        if (drained) ++f.drained;
        else ++f.direct;
        if (bytes < 7) ++unclassified;
        else if (data[0] & 0x40) ++f.reliable;
        return k;
    }

    Kind receive(const unsigned char* data, int bytes, bool drained, Count circuit)
    {
        const Kind k = packet(data, bytes, drained);
        if (bytes >= 7)
        {
            const Word id = (Word(data[1]) << 24) | (Word(data[2]) << 16)
                          | (Word(data[3]) << 8) | data[4];
            sequence(circuit, id, (data[0] & 0x20) != 0);
        }
        return k;
    }

    // Only timestamps and message classes shadow the two inbound FIFOs.
    // Start can occur with packets already queued before the observation.
    struct Queue
    {
        static constexpr Word Capacity = 8192;
        std::array<Word, Capacity> times{};
        std::array<Kind, Capacity> kinds{};
        Word depth = 0, peak = 0, front = 0, carry = 0;

        void seed(Word count) { carry = depth = peak = count; }
        Word age(Word now) const
        {
            return depth && !carry ? now - times[front] : 0;
        }
    };
    Queue high, low;

    void pop(Queue& q, Word now, Kind k, bool overwritten = false)
    {
        if (!q.depth) { ++queueMismatch; return; }
        if (q.carry)
        {
            --q.carry;
            ++preexisting;
        }
        else
        {
            const auto queued = q.kinds[q.front];
            if (overwritten) ++flow[queued].overwritten;
            else
            {
                if (queued != k) ++queueMismatch;
                ++flow[k].popped;
            }
            if (fine && q.age(now) > maxQueueUs) maxQueueUs = q.age(now);
        }
        q.front = (q.front + 1) % Queue::Capacity;
        --q.depth;
    }

    void push(Queue& q, Word now, Kind k, Word actualDepth)
    {
        if (q.depth && actualDepth == q.depth) pop(q, now, Other, true);
        if (q.depth >= Queue::Capacity || actualDepth != q.depth + 1)
        {
            ++queueMismatch;
            return;
        }
        const Word slot = (q.front + q.depth) % Queue::Capacity;
        q.times[slot] = now;
        q.kinds[slot] = k;
        ++q.depth;
        ++flow[k].queued;
        if (q.depth > q.peak) q.peak = q.depth;
    }
};
