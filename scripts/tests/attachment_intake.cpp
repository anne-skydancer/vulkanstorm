// SPDX-License-Identifier: GPL-3.0-or-later
// Renderer-free checks of the production socket observer.
#include "../../indra/llmessage/llattachmentintake.h"
#include <cassert>
#include <chrono>
#include <iostream>
#include <memory>

using Intake = LLAttachmentIntake;

static void checkPackets()
{
    auto a = std::make_unique<Intake>();
    unsigned char data[] = {0xc0, 0, 0, 0, 3, 0, 12};
    assert(a->receive(data, 7, false, 1) == Intake::Full);
    auto& full = a->flow[Intake::Full];
    assert(full.direct == 1 && full.drained == 0 && full.reliable == 1);
    for (unsigned char code = 13; code <= 16; ++code)
    {
        data[4]++;
        data[6] = code;
        const auto kind = a->receive(data, 7, true, 1);
        assert(kind == code - 12 && a->flow[kind].drained == 1);
    }
    data[6] = 255;
    assert(Intake::classify(data, 7) == Intake::Other);
    assert(a->receive(data, 6, false, 1) == Intake::Other);
    assert(a->receive(nullptr, 0, true, 0) == Intake::Other);
    assert(a->unclassified == 2 && a->gaps == 0);
    full.complete({true, true, 12}, false);
    full.complete({true, false, 3}, true);
    full.complete({true, false, 4}, false);
    full.complete({}, false);
    assert(full.handled == 1 && full.decoded == 3 && full.rejected == 3);
    assert(full.blocks == 19 && full.handledBlocks == 12);
    assert(full.exceptions == 1 && full.noHandler == 1);
}

static void checkOrdering()
{
    auto a = std::make_unique<Intake>();
    a->sequence(1, 0xfffffe, false);
    a->sequence(1, 1, false);
    a->sequence(2, 0, false);
    a->sequence(2, 2, false);
    assert(a->gaps == 3 && !a->fills);
    a->sequence(1, 0xffffff, false);
    a->sequence(2, 1, true);
    a->sequence(1, 0, true);
    a->sequence(1, 0, true);
    assert(a->fills == 3 && a->irregular == 1 && !a->untracked);
    a->sequence(2, 4, false);
    for (unsigned i = 5; i <= 1026; ++i) a->sequence(2, i, false);
    a->sequence(2, 1028, false);
    assert(a->untracked == 1);
    a->sequence(2, 3, true); // no false fill on displaced slot
    assert(a->fills == 3);
    a->sequence(2, 1027, true);
    a->sequence(2, 2029, false);
    assert(a->untracked == 1001 && a->gaps == a->fills + a->untracked);
    for (unsigned i = 3; i <= 17; ++i) a->sequence(i, 0, false);
    a->sequence(0, 0, false);
    a->sequence(1, 0x1000000, false);
    assert(a->outside == 3);
}

static void checkQueues()
{
    auto a = std::make_unique<Intake>();
    a->poll(50);
    a->poll(100050);
    a->poll(1100050);
    assert(a->polls == 3 && a->slowPolls == 2 && a->stalledPolls == 1 && a->maxPollUs == 1000000);
    a->high.seed(1);
    a->push(a->high, 0xfffffff0u, Intake::Full, 2);
    a->pop(a->high, 1, Intake::Other);
    assert(a->preexisting == 1 && a->high.age(16) == 32);
    a->pop(a->high, 16, Intake::Full);
    assert(a->maxQueueUs == 32 && !a->high.depth);
    constexpr auto capacity = Intake::Queue::Capacity;
    for (unsigned i = 0; i < capacity; ++i)
        a->push(a->low, i, Intake::Compressed, i + 1);
    a->push(a->low, capacity, Intake::Full, capacity);
    assert(a->low.depth == capacity && a->low.peak == capacity);
    assert(a->flow[Intake::Compressed].overwritten == 1);
    for (unsigned i = 1; i < capacity; ++i) a->pop(a->low, capacity, Intake::Compressed);
    a->pop(a->low, capacity, Intake::Full);
    assert(!a->low.depth && !a->queueMismatch && a->maxQueueUs == capacity);
    assert(a->flow[Intake::Full].popped == 2);
    a->fine = false;
    a->push(a->low, 0, Intake::Full, 1);
    a->pop(a->low, 0, Intake::Full);
    assert(a->flow[Intake::Full].popped == 3 && a->maxQueueUs == capacity);
}

int main()
{
    checkPackets();
    checkOrdering();
    checkQueues();
    auto a = std::make_unique<Intake>();
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    constexpr unsigned count = 400000;
    for (unsigned i = 0; i < count; ++i)
    {
        const auto now = [] {
            return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
        };
        a->poll(now());
        unsigned char data[] = {0xc0, 0, static_cast<unsigned char>(i >> 16),
            static_cast<unsigned char>(i >> 8), static_cast<unsigned char>(i), 0, 12};
        const auto kind = a->receive(data, 7, true, 1);
        a->push(a->low, static_cast<unsigned>(now()), kind, i % 400 + 1);
        if (i % 400 == 399)
            for (unsigned j = 0; j < 400; ++j) a->pop(a->low, static_cast<unsigned>(now()), kind);
    }
    const auto us = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    assert(!a->queueMismatch && !a->gaps && a->flow[Intake::Full].popped == count);
    std::cout << "attachment intake passed, observer bytes " << sizeof(Intake)
              << ", synthetic 400 buffered packets us " << us / (count / 400)
              << ", max simulated dwell us " << a->maxQueueUs << '\n';
}
