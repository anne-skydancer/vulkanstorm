// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <ostream>

namespace LLAttachmentTiming
{
// Fixed storage, no sorting on the viewer thread. Exact through 63 us,
// then 32 bins per doubling. Report the upper end of the nearest-rank
// sample's bin, at most 1/32 high and never above the observed maximum.
class Distribution
{
    std::array<std::uint32_t, 32 * 60> bins{};
    std::uint32_t count = 0, over50 = 0, over100 = 0;
    std::uint64_t maximum = 0;

public:
    void record(std::uint64_t us)
    {
        const auto width = std::bit_width(us);
        const auto shift = width > 6 ? width - 6 : 0;
        ++bins[(us >> shift) + 32 * shift];
        ++count;
        over50 += us > 50000;
        over100 += us > 100000;
        maximum = std::max(maximum, us);
    }

    std::uint64_t percentile(unsigned pct) const
    {
        if (!count) return 0;
        const auto rank = (std::uint64_t(count) * pct + 99) / 100;
        std::uint32_t cumulative = 0;
        for (std::size_t i = 0; i < bins.size(); ++i)
        {
            cumulative += bins[i];
            if (cumulative < rank) continue;
            if (i < 64) return i;
            const auto shift = i / 32 - 1;
            const auto upper = (std::uint64_t(32 + i % 32) << shift) | ((std::uint64_t(1) << shift) - 1);
            return std::min(maximum, upper);
        }
        return maximum;
    }

    void write(std::ostream& out, const char* name) const
    {
        out << ' ' << name << "_n=" << count
            << ' ' << name << "_p50_us=" << percentile(50)
            << ' ' << name << "_p95_us=" << percentile(95)
            << ' ' << name << "_p99_us=" << percentile(99)
            << ' ' << name << "_max_us=" << maximum
            << ' ' << name << "_over50ms=" << over50
            << ' ' << name << "_over100ms=" << over100;
    }
};

enum class Decision { Hold, Tighten, AtFloor, Ease, AtCeiling };

struct Window
{
    Distribution loop, display, network;
    std::uint32_t time_boxes = 0, message_caps = 0;
    float max_budget_ms = 0;
    std::array<std::uint32_t, 5> decisions{};
    float last_loss_pct = 0, last_load = 0, last_total_kbps = 0, last_task_kbps = 0;

    void throttle(Decision decision, float loss_pct, float load, float total_kbps, float task_kbps)
    {
        ++decisions[static_cast<std::size_t>(decision)];
        last_loss_pct = loss_pct;
        last_load = load;
        last_total_kbps = total_kbps;
        last_task_kbps = task_kbps;
    }

    void write(std::ostream& out) const
    {
        loop.write(out, "loop");
        display.write(out, "display");
        network.write(out, "network");
        out << " time_boxes=" << time_boxes << " message_caps=" << message_caps
            << " max_budget_ms=" << max_budget_ms
            << " hold=" << decisions[0] << " tighten=" << decisions[1] << " at_floor=" << decisions[2]
            << " ease=" << decisions[3] << " at_ceiling=" << decisions[4];
        if (decisions != decltype(decisions){})
            out << " last_loss_pct=" << last_loss_pct << " last_load=" << last_load
                << " last_total_kbps=" << last_total_kbps << " last_task_kbps=" << last_task_kbps;
    }

    void report(std::uint32_t second, bool finish);
};
static_assert(sizeof(Window) <= 24 * 1024);
}

namespace LLAttachmentDelivery
{
// Owned by the existing attachment session. Main-loop callers only.
LLAttachmentTiming::Window* timingWindow();
}
