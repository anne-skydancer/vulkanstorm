// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// Layer 2 pure C++20 capability, seed-grant generation, early EstablishAgentCommunication
// caching, and EventQueue poll cancellation primitives.

#ifndef VKSTORM_TELEPORT_HANDOFF_H
#define VKSTORM_TELEPORT_HANDOFF_H

#include "teleport_types.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vkstorm::teleport
{
    // Generation-stamped seed capability state machine for a single LLViewerRegion instance.
    // Fixes three live bugs:
    //  1. Superseded coroutines incrementing mSeedCapAttempts and invalidating newer coroutines (ping-pong loop).
    //  2. setSeedCapability(newUrl) clearing mCapabilities & mEventPoll while leaving capabilitiesReceived() == true.
    //  3. Replacement regions copying an identical "Seed" URL string and skipping real capability grant + EventPoll init.
    class SeedCapTracker
    {
    public:
        enum class State : std::uint8_t
        {
            Init = 0,
            Pending,
            Received,
            Error
        };

        enum class ReplyAction : std::uint8_t
        {
            StaleIgnored = 0,
            Accepted,
            Retry,
            Exhausted
        };

        struct GrantStart
        {
            bool          should_launch    = false;
            bool          stop_active_poll = false;
            bool          clear_caps_map   = false;
            std::uint64_t generation       = 0;
        };

        [[nodiscard]] GrantStart beginGrant(std::string_view url, bool event_poll_live, bool force_refresh = false)
        {
            if (url.empty())
            {
                return {};
            }

            // An identical seed URL only counts as already-granted if this region instance actually
            // completed a primary capability grant AND its EventQueue poll is currently alive.
            if (!force_refresh && mSeedUrl == url)
            {
                if (mState == State::Received && event_poll_live)
                {
                    return GrantStart{ .should_launch = false, .generation = mGeneration };
                }
                if (mState == State::Pending)
                {
                    return GrantStart{ .should_launch = false, .generation = mGeneration };
                }
            }

            const bool had_caps_or_poll = (mState != State::Init) || !mSeedUrl.empty() || event_poll_live;
            mSeedUrl.assign(url);
            mState    = State::Pending;
            mAttempts = 0;
            ++mGeneration;

            return GrantStart{
                .should_launch    = true,
                .stop_active_poll = had_caps_or_poll,
                .clear_caps_map   = had_caps_or_poll,
                .generation       = mGeneration
            };
        }

        [[nodiscard]] ReplyAction onGrantSucceeded(std::uint64_t generation) noexcept
        {
            if (generation == 0 || generation != mGeneration || mState != State::Pending)
            {
                return ReplyAction::StaleIgnored;
            }
            ++mAttempts;
            mState = State::Received;
            return ReplyAction::Accepted;
        }

        [[nodiscard]] ReplyAction onGrantFailed(std::uint64_t generation, std::uint32_t max_attempts) noexcept
        {
            // Check generation FIRST before touching attempts or state: a stale coroutine
            // waking up after a new seed grant started must never mutate counters.
            if (generation == 0 || generation != mGeneration || mState != State::Pending)
            {
                return ReplyAction::StaleIgnored;
            }
            ++mAttempts;
            if (mAttempts < max_attempts)
            {
                return ReplyAction::Retry;
            }
            mState = State::Error;
            return ReplyAction::Exhausted;
        }

        void invalidate() noexcept
        {
            ++mGeneration;
            mState    = State::Init;
            mAttempts = 0;
            mSeedUrl.clear();
        }

        [[nodiscard]] constexpr State state() const noexcept { return mState; }
        [[nodiscard]] constexpr bool received() const noexcept { return mState == State::Received; }
        [[nodiscard]] constexpr bool failed() const noexcept { return mState == State::Error; }
        [[nodiscard]] constexpr std::uint64_t generation() const noexcept { return mGeneration; }
        [[nodiscard]] constexpr std::uint32_t attempts() const noexcept { return mAttempts; }
        [[nodiscard]] const std::string& seedUrl() const noexcept { return mSeedUrl; }

    private:
        std::uint64_t mGeneration = 0;
        std::uint32_t mAttempts   = 0;
        State         mState      = State::Init;
        std::string   mSeedUrl{};
    };

    // Bounded TTL cache for HTTP EstablishAgentCommunication events that arrive on the old
    // region's EventQueue before UDP EnableSimulator or TeleportFinish creates the target LLViewerRegion.
    class PendingSeedCapCache
    {
    public:
        static constexpr std::size_t kMaxEntries     = 16;
        static constexpr double      kDefaultTtlSec  = 30.0;

        struct Entry
        {
            HostEndpoint sim_host{};
            std::string  seed_url{};
            double       expires_at = 0.0;
        };

        [[nodiscard]] bool store(
            const UuidBytes& message_agent_id,
            const UuidBytes& expected_agent_id,
            HostEndpoint sim_host,
            std::string_view seed_url,
            double now_sec,
            double ttl_sec = kDefaultTtlSec)
        {
            if (expected_agent_id == kNullUuid || message_agent_id != expected_agent_id)
            {
                return false;
            }
            if (!sim_host.valid() || seed_url.empty())
            {
                return false;
            }

            pruneExpired(now_sec);

            for (auto& entry : mEntries)
            {
                if (entry.sim_host == sim_host)
                {
                    entry.seed_url.assign(seed_url);
                    entry.expires_at = now_sec + ttl_sec;
                    return true;
                }
            }

            if (mEntries.size() >= kMaxEntries)
            {
                mEntries.erase(mEntries.begin());
            }

            mEntries.push_back(Entry{
                .sim_host   = sim_host,
                .seed_url   = std::string(seed_url),
                .expires_at = now_sec + ttl_sec
            });
            return true;
        }

        [[nodiscard]] std::optional<std::string> consume(HostEndpoint sim_host, double now_sec)
        {
            pruneExpired(now_sec);
            for (auto it = mEntries.begin(); it != mEntries.end(); ++it)
            {
                if (it->sim_host == sim_host)
                {
                    std::string out = std::move(it->seed_url);
                    mEntries.erase(it);
                    return out;
                }
            }
            return std::nullopt;
        }

        void clear() noexcept
        {
            mEntries.clear();
        }

        [[nodiscard]] std::size_t size() const noexcept
        {
            return mEntries.size();
        }

    private:
        void pruneExpired(double now_sec) noexcept
        {
            std::erase_if(mEntries, [now_sec](const Entry& e) { return now_sec >= e.expires_at; });
        }

        std::vector<Entry> mEntries{};
    };

    // Thread-safe lifetime token for LLEventPoll -> mainloop WorkQueue callbacks.
    // Prevents already-queued EventQueue events from dispatching after region teardown or poll replacement.
    class EventPollToken
    {
    public:
        class GuardHandle
        {
        public:
            GuardHandle() = default;
            explicit GuardHandle(std::shared_ptr<const std::atomic<bool>> flag) noexcept
                : mFlag(std::move(flag))
            {
            }

            [[nodiscard]] bool isLive() const noexcept
            {
                return mFlag && mFlag->load(std::memory_order_acquire);
            }

        private:
            std::shared_ptr<const std::atomic<bool>> mFlag{};
        };

        EventPollToken()
            : mFlag(std::make_shared<std::atomic<bool>>(true))
        {
        }

        EventPollToken(const EventPollToken&)            = delete;
        EventPollToken& operator=(const EventPollToken&) = delete;

        EventPollToken(EventPollToken&& other) noexcept
            : mFlag(std::move(other.mFlag))
        {
        }

        EventPollToken& operator=(EventPollToken&& other) noexcept
        {
            if (this != &other)
            {
                cancel();
                mFlag = std::move(other.mFlag);
            }
            return *this;
        }

        ~EventPollToken()
        {
            cancel();
        }

        void cancel() noexcept
        {
            if (mFlag)
            {
                mFlag->store(false, std::memory_order_release);
            }
        }

        void reset()
        {
            cancel();
            mFlag = std::make_shared<std::atomic<bool>>(true);
        }

        [[nodiscard]] GuardHandle handle() const noexcept
        {
            return GuardHandle{ mFlag };
        }

        [[nodiscard]] bool isLive() const noexcept
        {
            return mFlag && mFlag->load(std::memory_order_acquire);
        }

    private:
        std::shared_ptr<std::atomic<bool>> mFlag{};
    };
} // namespace vkstorm::teleport

#endif // VKSTORM_TELEPORT_HANDOFF_H
