// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llmeshstream.h"
#include <cstdint>
#include <ostream>

namespace llmeshstream
{
// Development only. Main-thread handoff through geometry publication, with
// skin callbacks counted separately. Byte estimates exclude worker queues.
struct DeliveryPass
{
    Consumption results;
    std::size_t before = 0, before_bytes = 0, after = 0, after_bytes = 0;
    std::size_t callbacks = 0, skins = 0;
    std::uint64_t interval_us = 0, geometry_us = 0;
};

struct DeliveryWindow
{
    std::size_t passes = 0, peak = 0, peak_bytes = 0, left = 0, left_bytes = 0;
    std::size_t served = 0, served_bytes = 0, discarded = 0, discarded_bytes = 0;
    std::size_t callbacks = 0, skins = 0;
    std::uint64_t total_us = 0, max_us = 0;
    DeliveryPass stall; // work following the longest preceding interval

    void add(const DeliveryPass& p)
    {
        if (!passes || p.interval_us > stall.interval_us) stall = p;
        ++passes;
        peak = (std::max)(peak, p.before);
        peak_bytes = (std::max)(peak_bytes, p.before_bytes);
        left = p.after;
        left_bytes = p.after_bytes;
        served += p.results.served;
        served_bytes += p.results.bytes;
        discarded += p.before - p.after - p.results.served;
        discarded_bytes += p.results.discarded_bytes;
        callbacks += p.callbacks;
        skins += p.skins;
        total_us += p.geometry_us;
        max_us = (std::max)(max_us, p.geometry_us);
    }

    friend std::ostream& operator<<(std::ostream& out, const DeliveryWindow& w)
    {
        const auto& p = w.stall;
        return out << " passes=" << w.passes << " peak=" << w.peak << " peak_bytes=" << w.peak_bytes
                   << " left=" << w.left << " left_bytes=" << w.left_bytes
                   << " served=" << w.served << " served_bytes=" << w.served_bytes
                   << " discarded=" << w.discarded << " discarded_bytes=" << w.discarded_bytes
                   << " callbacks=" << w.callbacks << " skin_callbacks=" << w.skins
                   << " geometry_us=" << w.total_us << " max_geometry_us=" << w.max_us
                   << " interval_us=" << p.interval_us << " before=" << p.before
                   << " before_bytes=" << p.before_bytes << " after=" << p.after << " after_bytes=" << p.after_bytes
                   << " pass_served=" << p.results.served << " pass_bytes=" << p.results.bytes
                   << " pass_callbacks=" << p.callbacks << " pass_skin_callbacks=" << p.skins
                   << " pass_geometry_us=" << p.geometry_us;
    }
};

struct DeliveryLog
{
    static constexpr unsigned duration = 180;
    double start = 0.;
    unsigned second = 0;
    DeliveryWindow window;
    DeliveryPass pass;
    bool recording = false;

    // At most one line per nonempty second. A gap does not generate a
    // catch-up burst. Keep the previous queue balance across boundaries.
    template<class Report>
    void begin(double now, bool work, Report report)
    {
        if (second > duration) return;
        if (!second)
        {
            if (!work) return;
            start = now;
            second = 1;
        }
        const double elapsed = now - start;
        if (elapsed >= second)
        {
            if (window.passes) report(second, window);
            window = {};
            second = static_cast<unsigned>((std::min)(elapsed, double(duration))) + 1;
        }
        recording = work && second <= duration;
        if (recording)
        {
            const auto carry = pass.after_bytes;
            pass = {};
            pass.before_bytes = carry;
        }
    }

    void finish()
    {
        pass.after_bytes = pass.before_bytes - pass.results.bytes - pass.results.discarded_bytes;
        window.add(pass);
        recording = false;
    }
};
static_assert(sizeof(DeliveryLog) <= 512);
}
