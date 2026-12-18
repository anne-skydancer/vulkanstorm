// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "api.h"
#include <chrono>
#include <deque>
#include <limits>

namespace render::gl46
{
// One ordered GL queue. The front fence is the only one we need to poll.
// CPU-visible progress advances only after a successful GL wait.
class Timeline
{
    Api& api;
    std::deque<GLsync> pending;
    std::uint64_t done = 0;

    bool advance(GLuint64 timeout)
    {
        const auto result = api.ClientWaitSync(pending.front(),0,timeout);
        if (result == GL_TIMEOUT_EXPIRED) return false;
        if (result != GL_ALREADY_SIGNALED && result != GL_CONDITION_SATISFIED)
            throw std::runtime_error("GL completion failed");
        api.DeleteSync(pending.front());
        pending.pop_front();
        ++done;
        return true;
    }

public:
    explicit Timeline(Api& gl) : api(gl) {}
    Timeline(const Timeline&) = delete;
    Timeline& operator=(const Timeline&) = delete;
    ~Timeline() { for (auto fence : pending) api.DeleteSync(fence); }
    void abandonOnReset() noexcept { pending.clear(); }

    std::uint64_t completed() const { return done; }
    std::uint64_t submitted() const { return done+pending.size(); }
    std::uint64_t next() const
    {
        if (submitted()==std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("timeline exhausted");
        return submitted()+1;
    }
    void submit()
    {
        (void)next();
        pending.emplace_back(nullptr);
        pending.back()=api.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
        if (!pending.back())
        {
            pending.pop_back();
            throw std::runtime_error("GL fence creation failed");
        }
        // This offscreen queue has no implicit swap to flush commands.
        glFlush();
    }
    void poll()
    {
        while (!pending.empty() && advance(0)) {}
    }
    void wait(std::uint64_t until)
    {
        if (until>submitted()) throw std::logic_error("unsubmitted receipt");
        using namespace std::chrono;
        const auto deadline = steady_clock::now()+seconds(5);
        while (done<until)
        {
            const auto left = duration_cast<nanoseconds>(deadline-steady_clock::now()).count();
            if (left<=0 || !advance(static_cast<GLuint64>(left)))
                throw std::runtime_error("GL completion timed out");
        }
    }
};
} // namespace render::gl46
