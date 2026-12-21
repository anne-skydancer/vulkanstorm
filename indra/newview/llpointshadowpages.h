// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "llshadowpagetable.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

// Native point-light depth, one lamp per cache. The caller must know the
// complete receiver set *after* normal offsets and face selection. Delayed
// votes can prioritize work but can never certify a current receiver. When
// that information is unavailable, keep the full six-face renderer.
namespace llshadowpages::native
{
constexpr int quantum = llprojectorpool::kCellGuard;
constexpr int bins = interior / quantum;
constexpr int extent = pitch / quantum;
constexpr int page = (128 + 2 * quantum) / quantum;
static_assert(quantum == 16 && bins == 32 && extent == 34 && page == 10);

// Current deferred draw only. The scalar and packet receivers reconstruct
// the same eye-space position from inv_proj. Intersect the four side planes
// with each guarded point face. Ignore near/far clipping and include the
// apex, so the test cannot remove an off-camera caster of a visible shadow.
// The fixed cache remains intact across camera changes and multiple views.
inline unsigned receiverFaces(const float* projection, const float* fromEye, float farZ)
{
    constexpr unsigned all = 63;
    if (!projection || !fromEye || !(farZ > .05f && farZ <= 1024.f)) return all;
    const auto* p = projection;
    const auto* m = fromEye;
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(p[i]) || !std::isfinite(m[i])) return all;
    // Recognize an ordinary perspective matrix, including off-axis views.
    // Skip orthographic, oblique, reversed, and poorly conditioned cases.
    if (p[1] || p[2] || p[3] || p[4] || p[6] || p[7] || p[12] || p[13] || p[15] ||
        p[11] != -1 || p[0] < .01f || p[5] < .01f || p[0] > 100 || p[5] > 100 ||
        std::abs(p[8]) > 4 || std::abs(p[9]) > 4 || p[10] > -1.00001f || p[10] < -100 ||
        p[14] > -.001f || p[14] < -1024 || m[3] || m[7] || m[11] || m[15] != 1)
        return all;
    const double distance = std::max({std::abs(m[12]), std::abs(m[13]), std::abs(m[14])});
    if (distance <= farZ + .125 || distance > 4096) return all;
    // fromEye contains the inverse of the draw's view basis. Require a
    // rigid transform to use the transpose below. Reflections also qualify.
    for (int i = 0; i < 3; ++i)
        for (int j = i; j < 3; ++j)
        {
            double dot = 0;
            for (int k = 0; k < 3; ++k) dot += double(m[4*i+k]) * m[4*j+k];
            if (std::abs(dot - (i == j ? 1. : 0.)) > 1.e-5) return all;
        }

    // The biased receiver can move at most .025 m along its geometric
    // normal plus .020 m toward the lamp. Allow .05 m and a further
    // relative margin for basis, projection and shader arithmetic.
    constexpr double tangent = double(pitch) / interior;
    const double slack = .05 + .001 * (1. + distance + farZ);
    constexpr int major[] = {2, 0, 0, 1, 1, 2};
    constexpr int sign[] = {-1, 1, -1, 1, -1, 1};
    unsigned mask = all;
    for (int axis = 0; axis < 2; ++axis)
        for (int side : {-1, 1})
        {
            // Inside when clip.w + side * clip[axis] >= 0. Bring that
            // plane into lamp space via eye = transpose(M) * (local - t).
            const double a = side * double(p[5*axis]);
            const double b = side * double(p[8+axis]) - 1.;
            double n[3];
            double offset = slack * (std::abs(a) + std::abs(b));
            for (int k = 0; k < 3; ++k)
            {
                n[k] = m[4*axis+k] * a + m[8+k] * b;
                offset -= n[k] * m[12+k];
            }
            if (offset >= 0) continue;
            for (int face = 0; face < 6; ++face)
            {
                const int k = major[face];
                const double rim = tangent * (std::abs(n[(k+1)%3]) + std::abs(n[(k+2)%3]));
                if (offset + farZ * (sign[face] * n[k] + rim) < 0)
                    mask &= ~(1u << face);
            }
        }
    return mask;
}

struct Generation
{
    uint64_t lamp = 0;
    uint64_t content = 0; // includes caster geometry, pose, material, LOD and region shifts
    std::array<float, 3> origin{};
    float radius = 0;
    bool operator==(const Generation&) const = default;
};

struct Stamp
{
    Generation generation;
    uint64_t submission = 0; // increasing, including failed submissions
    bool operator==(const Stamp&) const = default;
};

// Packed 16x16 receiver bins, before guard expansion. Supply every face
// used at a seam. A vote at the edge maps to the outermost interior bin.
struct Demand
{
    Stamp stamp;
    std::array<std::array<uint32_t, bins>, 6> rows{};
    bool complete = false;
};

// Half-open native rectangles in 16-texel units. Never change the viewport
// or reproject a face to its crop. The projection is always 544 by 544.
struct Region
{
    int x0 = extent, y0 = extent, x1 = 0, y1 = 0;
    bool empty() const { return x0 >= x1 || y0 >= y1; }
    int area() const { return empty() ? 0 : (x1 - x0) * (y1 - y0); }
    bool contains(const Region& r) const
    {
        return r.empty() || (x0 <= r.x0 && y0 <= r.y0 && x1 >= r.x1 && y1 >= r.y1);
    }
    bool overlaps(const Region& r) const
    {
        return !empty() && !r.empty() && x0 < r.x1 && x1 > r.x0 && y0 < r.y1 && y1 > r.y0;
    }
    Region shifted(int dx, int dy) const { return {x0+dx, y0+dy, x1+dx, y1+dy}; }
    Region padded(int n) const
    {
        return {std::max(0, x0-n), std::max(0, y0-n), std::min(extent, x1+n), std::min(extent, y1+n)};
    }
};

struct Window
{
    Region source;
    int dx = 0, dy = 0;
    Region destination() const { return source.shifted(dx, dy); }
};

struct Draw
{
    int face;
    Region crop;
    std::vector<Region> copies{}; // source subrectangles, translated by faces[face]
};

struct Budget
{
    // Both draw count and aggregate area are bounded. The six former
    // 128² roots may fund native work ONLY when they would be rendered.
    unsigned draws = 0;
    unsigned pages = 0;
};

struct Batch
{
    unsigned bank = 0;
    std::array<Window, 6> faces{};
    std::vector<Draw> draws;
    unsigned area = 0; // number of 16x16 depth blocks
};

enum class Result { Ready, Empty, Uncertain, Busy, Capacity, OverBudget, Failed };

namespace detail
{
using Mask = std::array<uint64_t, extent>;
using Masks = std::array<Mask, 6>;

inline uint64_t bits(int lo, int hi)
{
    return (uint64_t{1} << hi) - (uint64_t{1} << lo);
}

inline Masks expand(const Demand& demand)
{
    Masks result{};
    for (unsigned f = 0; f < result.size(); ++f)
        for (int y = 0; y < bins; ++y)
        {
            const uint64_t hit = demand.rows[f][y];
            const uint64_t guarded = hit | (hit << 1) | (hit << 2);
            for (int j = 0; j < 3; ++j) result[f][y+j] |= guarded;
        }
    return result;
}

// Draw through holes in an anchored scratch target, but never overwrite
// a previous reader's texels in the atlas. Combine identical scanlines.
inline void copies(Draw& draw, const Mask& valid)
{
    const Region& r = draw.crop;
    const uint64_t columns = bits(r.x0, r.x1);
    for (int y = r.y0; y < r.y1;)
    {
        uint64_t line = columns & ~valid[y];
        int end = y + 1;
        while (end < r.y1 && (columns & ~valid[end]) == line) ++end;
        while (line)
        {
            const int x = std::countr_zero(line);
            const int x1 = x + std::countr_one(line >> x);
            draw.copies.push_back({x, y, x1, end});
            line &= ~bits(x, x1);
        }
        y = end;
    }
}

inline Region bounds(const Mask& rows, Region clip = {0, 0, extent, extent})
{
    Region result;
    const uint64_t mask = bits(clip.x0, clip.x1);
    for (int y = clip.y0; y < clip.y1; ++y)
    {
        const uint64_t row = rows[y] & mask;
        if (!row) continue;
        result.x0 = std::min(result.x0, std::countr_zero(row));
        result.x1 = std::max(result.x1, 64 - std::countl_zero(row));
        result.y0 = std::min(result.y0, y);
        result.y1 = y + 1;
    }
    return result;
}

// Split only when the bounding boxes exceed the texel budget. Cut the
// rectangle that saves the most overdraw, preserving every demanded bit.
inline bool split(Batch& batch, const Masks& missing)
{
    int best = 0;
    size_t index = 0;
    Region first, second;
    for (size_t i = 0; i < batch.draws.size(); ++i)
    {
        const auto& d = batch.draws[i];
        const auto& r = d.crop;
        auto consider = [&](Region a, Region b)
        {
            a = bounds(missing[d.face], a);
            b = bounds(missing[d.face], b);
            const int saving = r.area() - a.area() - b.area();
            if (saving > best && !a.empty() && !b.empty())
            {
                best = saving;
                first = a;
                second = b;
                index = i;
            }
        };
        for (int x = r.x0 + 1; x < r.x1; ++x)
            consider({r.x0, r.y0, x, r.y1}, {x, r.y0, r.x1, r.y1});
        for (int y = r.y0 + 1; y < r.y1; ++y)
            consider({r.x0, r.y0, r.x1, y}, {r.x0, y, r.x1, r.y1});
    }
    if (!best) return false;
    batch.draws[index].crop = first;
    batch.draws.push_back({batch.draws[index].face, second});
    batch.area -= best;
    return true;
}

// Empty windows can be placed at the top/left boundary or against another
// window. Existing windows keep their translation for the entire generation.
inline bool pack(std::array<Window, 6>& windows, const std::array<Region, 6>& requested,
                 int width, int height)
{
    std::array<int, 6> order{0,1,2,3,4,5};
    std::sort(order.begin(), order.end(), [&](int a, int b)
    {
        return requested[a].area() > requested[b].area();
    });
    for (int f : order)
    {
        const Region& r = requested[f];
        if (r.empty() || !windows[f].source.empty()) continue;
        int bestX = width, bestY = height;
        for (int i = -1; i < 6; ++i)
        {
            const int y = i < 0 ? 0 : windows[i].destination().y1;
            if (y > bestY || y + r.y1 - r.y0 > height) continue;
            for (int j = -1; j < 6; ++j)
            {
                const int x = j < 0 ? 0 : windows[j].destination().x1;
                if ((y == bestY && x >= bestX) || x + r.x1 - r.x0 > width) continue;
                const Region candidate = r.shifted(x-r.x0, y-r.y0);
                if (std::none_of(windows.begin(), windows.end(), [&](const Window& w)
                                { return candidate.overlaps(w.destination()); }))
                {
                    bestX = x;
                    bestY = y;
                }
            }
        }
        if (bestY == height) return false;
        windows[f] = {r, bestX-r.x0, bestY-r.y0};
    }
    return true;
}
}

class Cache
{
public:
    // Each bank gets a separate, bounded suballocation. The second bank
    // allows replacement while a previous-generation reader is in flight.
    Cache(unsigned capacityPages, unsigned rowBlocks)
    {
        constexpr unsigned maximum = 6 * extent * extent;
        if (rowBlocks && rowBlocks <= maximum)
        {
            mWidth = int(rowBlocks);
            mHeight = int(std::min<uint64_t>(maximum, uint64_t(capacityPages)*page*page) / rowBlocks);
        }
    }
    int width() const { return mWidth * quantum; }
    int height() const { return mHeight * quantum; }

    // One ordered render thread. Issue anchored, scissored draws to a
    // scratch target, then copy only the indicated new rows into the bank.
    // Sample only after resolve() returns Ready. Fence even failed batches.
    template<class Submit>
    Result resolve(const Stamp& current, const Demand& demand, Budget limit, uint64_t completed, Submit submit)
    {
        mReady = false;
        const auto& g = current.generation;
        if (current.submission <= mLast || completed < mCompleted || completed >= current.submission ||
            !demand.complete || demand.stamp != current || !(g.radius > 0) || !std::isfinite(g.radius) ||
            !std::all_of(g.origin.begin(), g.origin.end(), [](float v) { return std::isfinite(v); }))
            return Result::Uncertain;
        mCompleted = completed;
        mLast = current.submission;
        auto missing = detail::expand(demand);
        std::array<Region, 6> requested{};
        bool used = false;
        bool refresh = !mActive || g != mGeneration;
        bool newFace = false;
        for (size_t f = 0; f < requested.size(); ++f)
        {
            requested[f] = detail::bounds(missing[f]);
            if (requested[f].empty()) continue;
            used = true;
            if (mFaces[f].source.empty()) newFace = true;
            else if (!mFaces[f].source.contains(requested[f])) refresh = true;
        }
        if (!used) return Result::Empty;
        // A long camera turn can leave a reserved window, or expose a
        // new face with no contiguous room. Repack in a retired bank only
        // if the entire current view can be redrawn on this same budget.
        if (!refresh && newFace)
        {
            auto trial = mFaces;
            refresh = !detail::pack(trial, requested, mWidth, mHeight);
        }
        Batch batch;
        batch.bank = mBank;
        if (refresh && mLastUse[batch.bank] > completed) batch.bank ^= 1;
        if (refresh && mLastUse[batch.bank] > completed) return Result::Busy;
        if (!refresh) batch.faces = mFaces;
        for (int f = 0; f < 6; ++f)
        {
            if (requested[f].empty()) continue;
            if (!refresh)
                for (int y = 0; y < extent; ++y) missing[f][y] &= ~mValid[f][y];
            const Region r = detail::bounds(missing[f]);
            if (!r.empty())
            {
                batch.draws.push_back({f, r});
                batch.area += r.area();
            }
        }
        const uint64_t maxArea = uint64_t(limit.pages) * page * page;
        if (batch.draws.size() > limit.draws) return Result::OverBudget;
        while (batch.area > maxArea)
            if (batch.draws.size() == limit.draws || !detail::split(batch, missing)) return Result::OverBudget;
        if (!batch.draws.empty())
        {
            if (!refresh && mFailed > completed) return Result::Busy;
            if (!reserve(batch, requested)) return Result::Capacity;
            // Spend spare refresh area on a single native guard ring.
            // This avoids urgent edge work on the first small camera turn.
            if (refresh)
                for (auto& d : batch.draws)
                {
                    if (d.crop.area() != requested[d.face].area()) continue;
                    const Region grown = d.crop.padded(1);
                    const unsigned extra = grown.area() - d.crop.area();
                    if (batch.area + extra <= maxArea && batch.faces[d.face].source.contains(grown))
                    {
                        d.crop = grown;
                        batch.area += extra;
                    }
                }
            const detail::Mask clear{};
            for (auto& draw : batch.draws)
                detail::copies(draw, refresh ? clear : mValid[draw.face]);
            mLastUse[batch.bank] = mLast;
            if (refresh && batch.bank == mBank) mActive = false;
            if (!refresh) mFailed = mLast;
            if (!submit(static_cast<const Batch&>(batch))) return Result::Failed;
            mFailed = 0;
        }
        if (refresh) mValid = {};
        for (const auto& d : batch.draws)
            for (int y = d.crop.y0; y < d.crop.y1; ++y)
                mValid[d.face][y] |= detail::bits(d.crop.x0, d.crop.x1);
        mFaces = batch.faces;
        for (size_t f = 0; f < mUsed.size(); ++f) mUsed[f] = !requested[f].empty();
        mGeneration = g;
        mBank = batch.bank;
        mLastUse[mBank] = mLast;
        mActive = mReady = true;
        return Result::Ready;
    }

    // The full face size and filter remain unchanged. The atlas address
    // of virtual texel (0,0) may be negative. Every actual read is inside.
    bool lookup(const Stamp& current, unsigned face, unsigned& bank, int& x, int& y) const
    {
        if (!mReady || current.submission != mLast || current.generation != mGeneration ||
            face >= mFaces.size() || !mUsed[face]) return false;
        bank = mBank;
        x = quantum * mFaces[face].dx;
        y = quantum * mFaces[face].dy;
        return true;
    }

private:
    bool reserve(Batch& batch, std::array<Region, 6> request) const
    {
        // Reserve room for small camera changes. Extra space is unmapped
        // until filled by a subsequent draw. Prefer a tighter layout over
        // rejecting a complete request under pressure.
        bool newFace = false;
        for (size_t f = 0; f < request.size(); ++f)
            if (!request[f].empty() && batch.faces[f].source.empty()) newFace = true;
        if (!newFace) return true;
        auto placed = batch.faces;
        if (!detail::pack(placed, request, mWidth, mHeight)) return false;
        for (int axis = 0; axis < 2; ++axis)
            for (int ring = 0; ring < page / 2; ++ring)
                for (int f = 0; f < 6; ++f)
                {
                    if (request[f].empty() || !batch.faces[f].source.empty()) continue;
                    auto larger = request;
                    Region &r = larger[f];
                    Region next = r.padded(1);
                    r = axis ? Region{next.x0,r.y0,next.x1,r.y1} : Region{r.x0,next.y0,r.x1,next.y1};
                    if (r.area() == request[f].area()) continue;
                    auto trial = batch.faces;
                    if (detail::pack(trial, larger, mWidth, mHeight))
                    {
                        request = larger;
                        placed = trial;
                    }
                }
        batch.faces = placed;
        return true;
    }

    int mWidth = 0, mHeight = 0;
    bool mActive = false, mReady = false;
    unsigned mBank = 0;
    uint64_t mLast = 0, mCompleted = 0, mFailed = 0;
    std::array<uint64_t, 2> mLastUse{};
    Generation mGeneration{};
    std::array<Window, 6> mFaces{};
    std::array<bool, 6> mUsed{};
    detail::Masks mValid{};
};
}
