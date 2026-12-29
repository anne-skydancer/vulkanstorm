// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the viewer's per-window measurements without a network or GL.
#include "../../indra/newview/llattachmenttiming.h"

#include <cassert>
#include <chrono>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace LLAttachmentTiming;

static void check(std::vector<std::uint64_t> samples)
{
    Distribution d;
    for (auto us : samples) d.record(us);
    std::sort(samples.begin(), samples.end());
    for (unsigned pct : {1u, 50u, 95u, 99u, 100u})
    {
        const auto rank = (samples.size() * pct + 99) / 100;
        const auto exact = rank ? samples[rank - 1] : 0;
        const auto reported = d.percentile(pct);
        assert(reported >= exact && reported - exact <= exact / 32);
        if (rank) assert(reported <= samples.back());
    }
}

int main()
{
    check({});
    check({0, 0, 0});
    check({1, 0, 63, 64, 65, 66, 127, 128, 129});
    check({std::numeric_limits<std::uint64_t>::max()});
    check({322126, 913348, 16812, 34000, 89543, 25262, 13280});
    for (unsigned shift = 0; shift < 64; ++shift)
    {
        const auto edge = std::uint64_t(1) << shift;
        check({edge + 1, edge - 1, edge, edge});
    }
    // At 100 samples the 95th and 99th ranks must exclude the next tier.
    std::vector<std::uint64_t> mixed(50, 16667);
    mixed.resize(95, 50000);
    mixed.resize(99, 100000);
    mixed.push_back(900000);
    check(mixed);

    Window timing;
    for (auto value : mixed) timing.loop.record(value);
    timing.network.record(102);
    timing.display.record(100001);
    timing.message_caps = 1;
    timing.time_boxes = 2;
    timing.max_budget_ms = 25.0f;
    for (auto decision : {Decision::AtCeiling, Decision::AtFloor, Decision::Tighten, Decision::Ease, Decision::Hold})
        timing.throttle(decision, 0.75f, 0.5f, 3000.f, 1000.f);
    std::ostringstream line;
    timing.write(line);
    const auto text = line.str();
    assert(text.find("loop_n=100 ") != std::string::npos);
    assert(text.find("loop_max_us=900000 loop_over50ms=5 loop_over100ms=1") != std::string::npos);
    assert(text.find("display_n=1 display_p50_us=100001") != std::string::npos);
    assert(text.find("network_n=1 network_p50_us=102") != std::string::npos);
    assert(text.find("time_boxes=2 message_caps=1 max_budget_ms=25") != std::string::npos);
    assert(text.find("hold=1 tighten=1 at_floor=1 ease=1 at_ceiling=1") != std::string::npos);
    assert(text.find("last_loss_pct=0.75 last_load=0.5 last_total_kbps=3000 last_task_kbps=1000") != std::string::npos);
    timing = {};
    std::ostringstream empty;
    timing.write(empty);
    assert(empty.str().find("loop_n=0 loop_p50_us=0") != std::string::npos);
    assert(empty.str().find("last_loss_pct") == std::string::npos);

    // The sample path does not allocate or retain frame data. Measure it
    // separately from report-time formatting, memory probes and logging.
    constexpr unsigned frames = 1000000;
    const auto start = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < frames; ++i)
    {
        timing.loop.record(16000 + i % 42000);
        timing.display.record(5500 + i % 35000);
        timing.network.record(1000 + i % 2000);
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    const auto p50 = timing.loop.percentile(50);
    assert(p50 >= 35000 && p50 <= 38500);
    assert(timing.network.percentile(99) == 2999);
    assert(timing.display.percentile(99) > 40000);
    std::cout << "attachment timing checks passed, " << sizeof(Window) << " bytes/window, "
              << std::chrono::duration<double, std::nano>(elapsed).count() / frames
              << " ns per loop/display/network sample set\n";
}
