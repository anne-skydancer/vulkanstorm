// SPDX-License-Identifier: GPL-3.0-or-later
// Renderer-independent tag lifetime tests for the same directory as the viewer.
#include "lllamptransmission.h"
#include <cassert>
#include <iostream>
using namespace lltint;

int main()
{
    Directory d;
    Word gpu[slots]{};
    unsigned transfers = 0;
    auto sync = [&] {
        d.flush([&](Word first, Word count, const Word* data) {
            assert(first > 0 && first + count <= slots && count);
            std::copy_n(data, count, gpu + first);
            ++transfers;
        });
    };
    constexpr Word a = 0x80000012u;
    d.begin(a);
    const Word old = d.reserve(a);
    assert(old && !d.handle(a) && d.reserve(a) == old);
    sync();
    const auto tag = gpu[old];
    assert((tag % slots) == old && tag / slots == 1);
    d.publish(a);
    d.begin(a);
    const Word stage = d.reserve(a);
    sync();
    assert(stage && old != stage && d.handle(a) == old);
    const auto failed = gpu[stage];
    d.begin(a);
    assert(d.reserve(a) == stage);
    sync();
    assert(gpu[stage] != failed && gpu[old] == tag && d.handle(a) == old);
    d.publish(a);
    sync();
    assert(d.handle(a) == stage && gpu[stage] && !gpu[old]);
    d.begin(a);
    d.publish(a); // a newly solid-only tile loses the older tint
    sync();
    assert(!d.handle(a) && !gpu[stage]);
    sync();
    assert(transfers == 5);
    for (Word key=1; key<slots; ++key)
    {
        d.begin(key);
        assert(d.reserve(key));
        d.publish(key);
    }
    const Word stable = d.handle(7);
    d.begin(7);
    assert(!d.reserve(7) && d.handle(7) == stable);
    const Word reclaimed = d.handle(1);
    d.drop(1);
    assert(d.reserve(7) == reclaimed);
    d.drop(7);
    sync();
    assert(!gpu[stable] && !gpu[reclaimed] && !d.handle(7) && !d.handle(1));
    for (Word key=2; key<slots; ++key)
        if (key != 7) assert(gpu[d.handle(key)] != 0);

    // LIFO retries exercise real generation exhaustion in one hot slot.
    Directory hot;
    for (Word i=0; i < ~Word(0)/slots; ++i)
    {
        hot.begin(a);
        assert(hot.reserve(a) == 1);
    }
    hot.begin(a);
    assert(hot.reserve(a) == 2);
    assert(hot.clear());
    hot.begin(a);
    assert(hot.reserve(a) == 1);
    assert(!hot.clear());
    std::cout << "Tint directory passed: publication, retry, retirement, full table, generation rollover\n";
}
