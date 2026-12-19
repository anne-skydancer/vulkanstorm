// SPDX-License-Identifier: GPL-3.0-or-later
// Single-call shadow proxy experiment. All indices on the ABI are global.
#include <meshoptimizer/meshoptimizer.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

using Index = unsigned;
static_assert(sizeof(Index) == 4 && sizeof(float) == 4 && sizeof(size_t) == 8);

// If the reducer removes the entire part, keep a real triangle. Prefer
// nonzero area, with input order breaking ties (including degenerate parts).
static size_t largest(const float* vertices, const Index* indices, size_t count)
{
    double best = -1.;
    size_t result = 0;
    for (size_t i = 0; i < count; i += 3)
    {
        const auto* a = vertices + 3ull * indices[i];
        const auto* b = vertices + 3ull * indices[i+1];
        const auto* c = vertices + 3ull * indices[i+2];
        double squared = 0.;
        for (size_t j = 0; j < 3; ++j)
        {
            const size_t k = (j+1) % 3;
            const double cross = (double(b[j])-a[j]) * (double(c[k])-a[k])
                               - (double(b[k])-a[k]) * (double(c[j])-a[j]);
            squared += cross * cross;
        }
        if (squared > best)
        {
            best = squared;
            result = i;
        }
    }
    return result;
}

extern "C" __declspec(dllexport) int simplify_parts(
    const float* vertices, size_t vertex_count, const Index* indices, size_t triangles,
    const Index* counts, size_t parts, size_t target, int mode,
    Index* out, Index* out_counts) noexcept
{
    try
    {
        const size_t nonempty = std::count_if(counts, counts+parts, [](Index n){ return n != 0; });
        if (nonempty > triangles || target > triangles) return 1;
        // Share the remaining triangle budget by cumulative rounded weight.
        // The Python caller caps the total at UINT32_MAX / 3 triangles.
        const size_t weight = triangles - nonempty;
        const size_t extra = std::max(target, nonempty) - nonempty;
        size_t used = 0, assigned = 0, base = 0;
        constexpr Index missing = std::numeric_limits<Index>::max();
        std::vector<Index> local(vertex_count, missing), global, source, reduced;
        std::vector<float> positions;
        for (size_t p = 0; p < parts; ++p)
        {
            const size_t n = counts[p];
            out_counts[p] = 0;
            if (!n) continue;
            if (n > triangles - base) return 1;
            const auto* input = indices + 3 * base;
            base += n;
            used += n-1;
            const size_t quota = weight ? (used * extra + weight/2) / weight : 0;
            const size_t goal = 1 + quota - assigned;
            assigned = quota;
            if (goal >= n)
            {
                out = std::copy_n(input, 3*n, out);
                out_counts[p] = Index(n);
                continue;
            }
            // Reset just the vertices touched by this part. Never mix
            // coincident positions or shared indices across part boundaries.
            global.clear();
            positions.clear();
            source.resize(3*n);
            reduced.resize(3*n);  // meshoptimizer may exceed the requested size
            for (size_t i = 0; i < source.size(); ++i)
            {
                const Index v = input[i];
                if (v >= vertex_count) return 2;
                if (local[v] == missing)
                {
                    local[v] = Index(global.size());
                    global.push_back(v);
                    const float* xyz = vertices + size_t(v)*3;
                    positions.insert(positions.end(), xyz, xyz+3);
                }
                source[i] = local[v];
            }
            // Metric thresholds in the first recovered pose. They do not
            // prove a hard bound on surface error after animation.
            const float tolerance = mode == 2 ? .001f : mode == 3 ? .010f : 1.f;
            const unsigned flags = mode >= 2 ? unsigned(meshopt_SimplifyErrorAbsolute) : 0u;
            const size_t size = mode == 1
                ? meshopt_simplifySloppy(reduced.data(), source.data(), source.size(),
                    positions.data(), global.size(), 3*sizeof(float), nullptr, 3*goal, 1.f, nullptr)
                : meshopt_simplify(reduced.data(), source.data(), source.size(),
                    positions.data(), global.size(), 3*sizeof(float), 3*goal, tolerance, flags, nullptr);
            if (size > source.size() || size % 3) return 3;
            if (size)
            {
                for (size_t i = 0; i < size; ++i)
                {
                    if (reduced[i] >= global.size()) return 3;
                    *out++ = global[reduced[i]];
                }
                out_counts[p] = Index(size/3);
            }
            else
            {
                out = std::copy_n(input + largest(vertices, input, 3*n), 3, out);
                out_counts[p] = 1;
            }
            for (const auto v : global) local[v] = missing;
        }
        return base == triangles ? 0 : 1;
    }
    catch (...)
    {
        return 4;  // no C++ exceptions across the ctypes boundary
    }
}
