// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone test of the viewer's anonymous frame accounting. No GL context.
#include "../../indra/newview/llattachmentpresentationstats.h"

#include <cassert>
#include <chrono>
#include <iostream>
#include <memory>

using namespace LLAttachmentPresentation;
using namespace LLAttachmentPresentation::Detail;

int main()
{
    for (unsigned flags = 0; flags < 32; ++flags)
        assert(worldView(flags & 1, flags & 2, flags & 4, flags & 8, flags & 16) == (flags == 1));

    Evidence e;
    assert(e.route(0) == Route::None && e.gap(0, false) == Gap::NoView);
    assert(e.gap(0, true) == Gap::Loading);
    e.bridges.loaded = true;
    assert(e.gap(0, true) == Gap::NoRoots);
    e.bridges.roots = 1;
    assert(e.gap(0, true) == Gap::NoBridge);
    e.bridges.present = 1;
    assert(e.gap(0, true) == Gap::Disabled);
    e.bridges.enabled = 1;
    assert(e.gap(0, true) == Gap::Unstamped);
    e.bridges.wearer_stamped = true;
    assert(e.gap(0, true) == Gap::Unknown);
    e.skip(0, Skip::Palette);
    e.skip(0, Skip::Buffer);
    assert(e.gap(0, true) == Gap::Skipped && e.first_skip == Skip::Palette && e.skipped.count == 1);
    for (int pass = 0; pass < 100; ++pass) e.direct.mark(0);
    assert(e.route(0) == Route::Direct && e.gap(0, true) == Gap::None && e.direct.count == 1);
    assert(e.route(1) == Route::None && e.gap(1, true) == Gap::Unknown);

    e.display(1); // The image may predate the measurement interval.
    assert(e.route(1) == Route::UnknownImage && !e.retained && !e.fresh);
    e.madeImage(2, false);
    assert(e.route(2) == Route::None); // Regenerating a texture is not a world draw.
    e.display(2);
    assert(e.route(2) == Route::Fresh && !e.with_rig);
    e.madeImage(3, true);
    e.display(3);
    e.display(3);
    assert(e.route(3) == Route::Fresh && e.fresh == 2 && e.with_rig == 1);
    e.display(4);
    assert(e.route(4) == Route::Retained && e.retained == 1 && e.with_rig == 2);
    e.madeImage(5, false);
    e.display(6);
    assert(e.route(6) == Route::Retained && e.billboard.count == 5 && e.with_rig == 2);
    e.direct.mark(0xffffffffu);
    e.direct.mark(0);
    assert(e.direct.count == 3 && e.direct.at(0));
    e.bridges.frame = 10;
    e.bridges.roots = 0;
    e.bridges.truncated = true;
    assert(e.gap(10, true) == Gap::Unknown);

    auto table = std::make_unique<Table>();
    Evidence first;
    table->epoch -= std::chrono::seconds(2);
    first.madeImage(25, true);
    table->firstRig(first);
    assert(first.first_rig_ms == UINT32_MAX);
    first.display(26);
    table->firstRig(first);
    const auto first_ms = first.first_rig_ms;
    assert(first_ms >= 2000 && first_ms != UINT32_MAX);
    table->epoch -= std::chrono::seconds(1);
    first.direct.mark(27);
    table->firstRig(first);
    assert(first.first_rig_ms == first_ms);
    Evidence direct;
    direct.direct.mark(28);
    table->firstRig(direct);
    assert(direct.first_rig_ms >= 3000 && direct.first_rig_ms != UINT32_MAX);
    // Consecutive addresses in a 16-byte bucket exercise collision and removal.
    alignas(16) unsigned char people[4096]{};
    for (unsigned i = 0; i < 16; ++i) table->arrive(&people[i]);
    table->find(&people[9])->value.direct.mark(42);
    table->forget(&people[0]);
    assert(!table->find(&people[0]) && table->find(&people[9])->value.direct.at(42));
    table->arrive(&people[9]);
    assert(!table->find(&people[9])->value.direct.count);
    for (auto& person : people) table->arrive(&person);
    unsigned tracked = 0;
    for (auto& person : people) tracked += table->find(&person) != nullptr;
    assert(tracked <= table->slots.size() && tracked < sizeof(people) && table->find(&people[9]));

    // A repeatable upper-volume lookup workload, excluding GL and formatting.
    table = std::make_unique<Table>();
    for (unsigned i = 0; i < 100; ++i) table->arrive(&people[i * 32]);
    auto start_time = std::chrono::steady_clock::now();
    for (unsigned frame = 0; frame < 1000; ++frame)
        for (unsigned i = 0; i < 1000; ++i)
            table->find(&people[(i % 100) * 32])->value.direct.mark(frame);
    const auto duration = std::chrono::steady_clock::now() - start_time;
    unsigned frames = 0;
    for (const auto& slot : table->slots) frames += slot.value.direct.count;
    assert(frames == 100000);
    std::cout << "presentation checks passed, table bytes " << sizeof(Table)
              << ", frames " << frames << ", ns per lookup and mark "
              << std::chrono::duration<double, std::nano>(duration).count() / 1000000. << '\n';
}
