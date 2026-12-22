// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace render
{
enum class MemoryDomain : std::uint8_t
{
    MeshStore = 0,
    PlacementSlabs,
    LookSlabs,
    AuxStreamSlabs,
    StagingRings,
    CurrentReserve,
    GeometryArena,
    SceneCopies, // the CPU copies of the row owners (change detection), not device memory
    Count
};

inline constexpr std::size_t kMemoryDomainCount = static_cast<std::size_t>(MemoryDomain::Count);

struct DomainCounters
{
    std::uint64_t liveBytes{};
    std::uint64_t stagedBytes{};
    std::uint64_t retiringBytes{};
    std::uint64_t peakBytes{};
    std::uint64_t budgetBytes{UINT64_MAX};
    std::uint64_t denials{};

    constexpr std::uint64_t committedBytes() const noexcept
    {
        return liveBytes + stagedBytes + retiringBytes;
    }
};

struct MemorySnapshot
{
    std::array<DomainCounters, kMemoryDomainCount> domains{};
    std::uint64_t liveBytes{};
    std::uint64_t stagedBytes{};
    std::uint64_t retiringBytes{};
    std::uint64_t peakBytes{};
    std::uint64_t totalBudgetBytes{UINT64_MAX};
    std::uint64_t denials{};

    constexpr std::uint64_t committedBytes() const noexcept
    {
        return liveBytes + stagedBytes + retiringBytes;
    }
};

// Single-owner device memory ledger charging live, staged (transactional),
// and fence-retiring GPU bytes across Area 5 storage domains.
class MemoryLedger final
{
    struct PendingRetirement
    {
        MemoryDomain domain{};
        std::uint64_t bytes{};
        std::uint64_t fenceSerial{};
    };

    std::thread::id mOwnerThread{std::this_thread::get_id()};
    std::array<DomainCounters, kMemoryDomainCount> mDomains{};
    std::vector<PendingRetirement> mRetiring;
    std::uint64_t mTotalLive{};
    std::uint64_t mTotalStaged{};
    std::uint64_t mTotalRetiring{};
    std::uint64_t mTotalPeak{};
    std::uint64_t mTotalBudget{UINT64_MAX};
    std::uint64_t mTotalDenials{};
    std::uint64_t mCompletedSerial{};

    void verifyOwner() const
    {
        if (std::this_thread::get_id() != mOwnerThread)
        {
            throw std::logic_error("render::MemoryLedger accessed from non-owner thread");
        }
    }

    static constexpr bool wouldOverflowAdd(std::uint64_t a, std::uint64_t b) noexcept
    {
        return b > UINT64_MAX - a;
    }

    void updatePeaks(MemoryDomain domain) noexcept
    {
        auto& d = mDomains[static_cast<std::size_t>(domain)];
        d.peakBytes = std::max(d.peakBytes, d.committedBytes());
        mTotalPeak = std::max(mTotalPeak, mTotalLive + mTotalStaged + mTotalRetiring);
    }

    void rollbackStaged(MemoryDomain domain, std::uint64_t bytes) noexcept
    {
        auto& d = mDomains[static_cast<std::size_t>(domain)];
        d.stagedBytes -= bytes;
        mTotalStaged -= bytes;
    }

    void commitStaged(MemoryDomain domain, std::uint64_t bytes) noexcept
    {
        auto& d = mDomains[static_cast<std::size_t>(domain)];
        d.stagedBytes -= bytes;
        d.liveBytes += bytes;
        mTotalStaged -= bytes;
        mTotalLive += bytes;
        updatePeaks(domain);
    }

public:
    class Reservation final
    {
        MemoryLedger* mLedger{};
        MemoryDomain mDomain{};
        std::uint64_t mBytes{};

        friend class MemoryLedger;
        Reservation(MemoryLedger* ledger, MemoryDomain domain, std::uint64_t bytes) noexcept
            : mLedger(ledger), mDomain(domain), mBytes(bytes)
        {
        }

    public:
        Reservation() noexcept = default;
        Reservation(Reservation&& other) noexcept
            : mLedger(std::exchange(other.mLedger, nullptr)),
              mDomain(other.mDomain),
              mBytes(std::exchange(other.mBytes, 0))
        {
        }
        Reservation& operator=(Reservation&& other) noexcept
        {
            if (this != &other)
            {
                reset();
                mLedger = std::exchange(other.mLedger, nullptr);
                mDomain = other.mDomain;
                mBytes = std::exchange(other.mBytes, 0);
            }
            return *this;
        }
        Reservation(const Reservation&) = delete;
        Reservation& operator=(const Reservation&) = delete;

        ~Reservation()
        {
            reset();
        }

        explicit operator bool() const noexcept { return mLedger != nullptr; }
        std::uint64_t bytes() const noexcept { return mBytes; }
        MemoryDomain domain() const noexcept { return mDomain; }

        void reset() noexcept
        {
            if (mLedger)
            {
                if (mBytes)
                {
                    mLedger->rollbackStaged(mDomain, mBytes);
                }
                mLedger = nullptr;
                mBytes = 0;
            }
        }

        std::uint64_t commit() noexcept
        {
            if (!mLedger)
            {
                return 0;
            }
            const std::uint64_t committed = mBytes;
            if (committed)
            {
                mLedger->commitStaged(mDomain, committed);
            }
            mLedger = nullptr;
            mBytes = 0;
            return committed;
        }
    };

    explicit MemoryLedger(std::uint64_t totalBudgetBytes = UINT64_MAX)
        : mTotalBudget(totalBudgetBytes)
    {
        mRetiring.reserve(256);
    }

    MemoryLedger(const MemoryLedger&) = delete;
    MemoryLedger& operator=(const MemoryLedger&) = delete;

    void adoptCurrentThread() noexcept
    {
        mOwnerThread = std::this_thread::get_id();
    }

    void setTotalBudget(std::uint64_t bytes)
    {
        verifyOwner();
        mTotalBudget = bytes;
    }

    void setDomainBudget(MemoryDomain domain, std::uint64_t bytes)
    {
        verifyOwner();
        mDomains[static_cast<std::size_t>(domain)].budgetBytes = bytes;
    }

    void reserveRetirementCapacity(std::size_t extraEntries = 1)
    {
        verifyOwner();
        const std::size_t needed = mRetiring.size() + extraEntries;
        if (mRetiring.capacity() < needed)
        {
            mRetiring.reserve(std::max(needed, mRetiring.capacity() * 2 + 16));
        }
    }

    Reservation tryReserve(MemoryDomain domain, std::uint64_t bytes) noexcept
    {
        if (std::this_thread::get_id() != mOwnerThread)
        {
            return {};
        }
        if (bytes == 0)
        {
            return Reservation(this, domain, 0);
        }
        auto& d = mDomains[static_cast<std::size_t>(domain)];
        const std::uint64_t domainCommitted = d.committedBytes();
        const std::uint64_t totalCommitted = mTotalLive + mTotalStaged + mTotalRetiring;
        if (wouldOverflowAdd(domainCommitted, bytes) ||
            wouldOverflowAdd(totalCommitted, bytes) ||
            domainCommitted + bytes > d.budgetBytes ||
            totalCommitted + bytes > mTotalBudget)
        {
            ++d.denials;
            ++mTotalDenials;
            return {};
        }
        d.stagedBytes += bytes;
        mTotalStaged += bytes;
        updatePeaks(domain);
        return Reservation(this, domain, bytes);
    }

    // Call reserveRetirementCapacity() prior to irreversible GPU publication
    // when fenceSerial > completedSerial so retire() never allocates or throws.
    void retire(MemoryDomain domain, std::uint64_t bytes, std::uint64_t fenceSerial) noexcept
    {
        if (!bytes)
        {
            return;
        }
        auto& d = mDomains[static_cast<std::size_t>(domain)];
        d.liveBytes -= bytes;
        mTotalLive -= bytes;
        if (fenceSerial > mCompletedSerial)
        {
            d.retiringBytes += bytes;
            mTotalRetiring += bytes;
            mRetiring.push_back(PendingRetirement{domain, bytes, fenceSerial});
        }
    }

    void collect(std::uint64_t completedSerial) noexcept
    {
        if (completedSerial < mCompletedSerial)
        {
            return;
        }
        mCompletedSerial = completedSerial;
        std::size_t write = 0;
        for (std::size_t i = 0; i < mRetiring.size(); ++i)
        {
            const auto entry = mRetiring[i];
            if (entry.fenceSerial <= completedSerial)
            {
                auto& d = mDomains[static_cast<std::size_t>(entry.domain)];
                d.retiringBytes -= entry.bytes;
                mTotalRetiring -= entry.bytes;
            }
            else
            {
                mRetiring[write++] = entry;
            }
        }
        mRetiring.resize(write);
    }

    std::uint64_t completedSerial() const noexcept { return mCompletedSerial; }

    const DomainCounters& domain(MemoryDomain d) const noexcept
    {
        return mDomains[static_cast<std::size_t>(d)];
    }

    MemorySnapshot snapshot() const noexcept
    {
        return MemorySnapshot{
            mDomains,
            mTotalLive,
            mTotalStaged,
            mTotalRetiring,
            mTotalPeak,
            mTotalBudget,
            mTotalDenials};
    }
};
} // namespace render
