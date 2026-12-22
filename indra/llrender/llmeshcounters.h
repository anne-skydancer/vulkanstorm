// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// Every refusal, reserve use, carry-over and fallback of the Area 5 store is counted under a name,
// and each name is reported to the sink once per session on its first increment (A5). Nothing the
// store declines is dropped without a trace.
namespace render::mesh
{
#define RENDER_MESH_COUNTERS(X)                                                                     \
    X(storeRefusedInvalid)      /* non-finite data, bad index, bad weights, shape out of limits */ \
    X(storeRefusedFull)         /* page count, ledger budget or the backend refused a page */       \
    X(invalidPosition)          /* ...of which: a NaN or infinite position */                      \
    X(invalidNormal)            /* ...of which: a NaN or infinite normal */                        \
    X(invalidTangent)           /* ...of which: a NaN or infinite tangent */                       \
    X(invalidUv)                /* ...of which: a NaN or infinite texture coordinate */            \
    X(invalidWeights)           /* ...of which: bad skin data */                                    \
    X(invalidIndex)             /* ...of which: an index beyond the vertex count */                \
    X(invalidShape)             /* ...of which: wrong sizes, empty, over capacity, partial triangles */ \
    X(storeUploadFailed)        /* the upload callback reported failure */                          \
    X(storeWrongThread)         /* store used off the owner thread */                               \
    X(storeStaleRelease)        /* release of a handle that is not resident */                      \
    X(rowRefusedBudget)         /* a row table could not grow (slab count or ledger budget) */      \
    X(rowStaleRef)              /* a row reference that no longer names a live row */               \
    X(rowsCarriedOver)          /* dirty rows left for a later frame (counted in rows) */           \
    X(rowsPublishedFromReserve) /* current rows published through the bounded reserve */            \
    X(ringWaited)               /* admission waited on a busy ring slot's fence */                  \
    X(ringWaitTimedOut)         /* the bounded wait expired, the work was carried over */           \
    X(arrivalWaitsForRebuild)   /* an asset upload waits until the drawable has finished its rebuild */ \
    X(arrivalDeferred)          /* an asset upload was left for a later frame (budget) */           \
    X(arrivalRefused)           /* an asset upload was refused and will be retried */               \
    X(volumeIneligible)         /* a volume 5A does not store (rigged, flexi, over limits, ...) */  \
    X(bindingNotReady)          /* a binding queried before every row and range was copied */

enum class Counter : std::uint8_t
{
#define X(name) name,
    RENDER_MESH_COUNTERS(X)
#undef X
    Count
};

inline constexpr std::size_t kCounterCount = static_cast<std::size_t>(Counter::Count);

inline constexpr const char* counterName(Counter c) noexcept
{
    constexpr const char* names[] = {
#define X(name) #name,
        RENDER_MESH_COUNTERS(X)
#undef X
    };
    return names[static_cast<std::size_t>(c)];
}

class Counters final
{
public:
    using Sink = void (*)(void* user, Counter counter, std::uint64_t value);

private:
    std::array<std::uint64_t, kCounterCount> mValues{};
    Sink mSink{};
    void* mUser{};

public:
    void setSink(Sink sink, void* user = nullptr) noexcept
    {
        mSink = sink;
        mUser = user;
    }

    void bump(Counter c, std::uint64_t n = 1) noexcept
    {
        if (!n)
        {
            return;
        }
        auto& v = mValues[static_cast<std::size_t>(c)];
        const bool first = (v == 0);
        v += n;
        if (first && mSink)
        {
            mSink(mUser, c, v);
        }
    }

    std::uint64_t operator[](Counter c) const noexcept { return mValues[static_cast<std::size_t>(c)]; }

    std::uint64_t total() const noexcept
    {
        std::uint64_t sum = 0;
        for (auto v : mValues)
        {
            sum += v;
        }
        return sum;
    }
};
} // namespace render::mesh
