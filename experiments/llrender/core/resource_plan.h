// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "frame_plan.h"
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <tuple>

namespace render::sync
{
using Id = std::uint64_t;
enum class Kind { buffer, image };
enum class Stage { transfer, vertexInput, indirect, vertex, fragment, compute, colorOutput, depthTests };
enum class Access { transferRead, transferWrite, vertex, index, indirect, uniform, sample,
                    storageRead, storageWrite, colorWrite, depthWrite, colorAccumulate };
enum class Layout { buffer, undefined, transferSrc, transferDst, shaderRead, general, color, depth };
enum class Hazard { RAW, WAR, WAW, RAR }; // RAR only for a change of layout

// All views of the same physical allocation name its same nonzero ID.
struct Range
{
    Id id;
    Kind kind;
    std::uint64_t offset, size; // byte interval or array layer interval
    std::uint32_t mip, mips;
    static Range buffer(Id allocation, std::uint64_t start, std::uint64_t bytes)
    {
        return {allocation, Kind::buffer, start, bytes, 0, 1};
    }
    static Range image(Id allocation, std::uint32_t layer=0, std::uint32_t layers=1,
                      std::uint32_t firstMip=0, std::uint32_t levels=1)
    {
        return {allocation, Kind::image, layer, layers, firstMip, levels};
    }
    bool operator==(const Range&) const = default;
};

struct Use
{
    Range range;
    std::uint64_t version; // exact version consumed by reads, new version established by writes
    Stage stage;
    Access access;
};

struct Event
{
    std::uint64_t submission, pass, version;
    Stage stage;
    Access access;
    bool operator==(const Event&) const = default;
};

struct Edge
{
    Range range;
    Hazard hazard;
    Event before, after;
};

struct Transition
{
    Range range;
    Layout before, after;
    Event destination;
};

struct Step
{
    std::vector<Edge> edges;
    std::vector<Transition> transitions; // once per affected image region, even with multiple edges
};

// One planner per ordered queue. Call step once per pass in submission order.
// Submission IDs are nonzero and nondecreasing. Pass numbers count from one
// across the queue. Zero denotes a writer imported before any use of its range.
// The device supplies a fresh ID for each allocation lifetime, even if a
// driver name is recycled. Use increasing versions per overwritten region.
// Example: planner.image(1);
// planner.step(1, {{Range::image(1), 1, Stage::transfer, Access::transferWrite}});
// planner.step(1, {{Range::image(1), 1, Stage::fragment, Access::sample}});
class Planner
{
public:
    void buffer(Id id, std::uint64_t bytes);
    void image(Id id, std::uint32_t layers=1, std::uint32_t mips=1);
    void retire(Id id, std::uint64_t completedSubmission); // after device fence completion
    void import(Use producer); // initialize an untouched region with its external writer
    Step step(std::uint64_t submission, std::span<const Use> uses);
    Step step(std::uint64_t submission, std::initializer_list<Use> uses)
    {
        return step(submission, std::span<const Use>(uses.begin(), uses.size()));
    }

    // The logical compiler picks live passes and their order. Physical views
    // are indexed by declaration, so the same bindings work after pruning.
    // Each binding list contains reads then writes, both in declaration order.
    std::vector<Step> plan(std::uint64_t submission, const render::Plan& order,
                           std::span<const std::vector<Use>> bindings);

private:
    struct State
    {
        Event writer{}; // version zero marks an uninitialized region
        std::vector<Event> readers;
        Layout layout = Layout::undefined;
        bool operator==(const State&) const = default;
    };
    struct Region { Range range; State state; };
    struct Allocation { Range extent; std::vector<Region> regions; };
    std::unordered_map<Id, Allocation> allocations;
    std::uint64_t lastSubmission = 0, lastPass = 0;

    void add(Range extent);
    Step record(std::uint64_t submission, std::span<const Use> uses, bool importing);
    static void update(Region& region, Event event, Layout layout, bool importing, Step& step);
    static void coalesce(std::vector<Region>& regions, Range extent);
};

namespace detail
{
inline bool writes(Access access)
{
    return access == Access::transferWrite || access == Access::storageWrite ||
           access == Access::colorWrite || access == Access::depthWrite || access == Access::colorAccumulate;
}

inline Layout validate(const Use& use, const Range& extent)
{
    const auto& r = use.range;
    // Check by subtraction first. All subsequent half-open endpoints fit.
    if (!use.version || r.kind != extent.kind || !r.size || r.offset >= extent.size ||
        r.size > extent.size-r.offset || !r.mips || r.mip >= extent.mips ||
        r.mips > extent.mips-r.mip)
        throw std::invalid_argument("invalid resource version or range");

    const bool buffer = r.kind == Kind::buffer;
    const auto stage = use.stage;
    const bool shader = stage == Stage::vertex || stage == Stage::fragment || stage == Stage::compute;
    switch (use.access)
    {
    case Access::transferRead:
    case Access::transferWrite:
        if (stage == Stage::transfer)
            return buffer ? Layout::buffer :
                   (use.access == Access::transferRead ? Layout::transferSrc : Layout::transferDst);
        break;
    case Access::vertex:
    case Access::index:
        if (buffer && stage == Stage::vertexInput) return Layout::buffer;
        break;
    case Access::indirect:
        if (buffer && stage == Stage::indirect) return Layout::buffer;
        break;
    case Access::uniform:
        if (buffer && shader) return Layout::buffer;
        break;
    case Access::sample:
        if (!buffer && shader) return Layout::shaderRead;
        break;
    case Access::storageRead:
    case Access::storageWrite:
        if (shader) return buffer ? Layout::buffer : Layout::general;
        break;
    case Access::colorWrite:
    case Access::colorAccumulate:
        if (!buffer && stage == Stage::colorOutput) return Layout::color;
        break;
    case Access::depthWrite:
        if (!buffer && stage == Stage::depthTests) return Layout::depth;
        break;
    }
    throw std::invalid_argument("stage, resource and access disagree");
}

inline bool overlaps(const Range& a, const Range& b)
{
    return a.id == b.id && a.offset < b.offset+b.size && b.offset < a.offset+a.size &&
           a.mip < b.mip+b.mips && b.mip < a.mip+a.mips;
}

inline Access consumer(render::Access access)
{
    switch (access)
    {
    case render::Access::storage:
    case render::Access::image: return Access::storageRead;
    case render::Access::vertex: return Access::vertex;
    case render::Access::index: return Access::index;
    case render::Access::indirect: return Access::indirect;
    case render::Access::sample: return Access::sample;
    case render::Access::copyBuffer:
    case render::Access::copyTexture: return Access::transferRead;
    }
    throw std::invalid_argument("unknown logical input");
}

inline bool producer(Write writer, const Use& use)
{
    switch (writer)
    {
    case Write::storageBuffer: return use.range.kind == Kind::buffer && use.access == Access::storageWrite;
    case Write::storageImage: return use.range.kind == Kind::image && use.access == Access::storageWrite;
    case Write::depth: return use.access == Access::depthWrite;
    case Write::color: return use.access == Access::colorWrite || use.access == Access::colorAccumulate;
    case Write::texture:
    case Write::buffer: return false; // external only
    }
    return false;
}

// Keep untouched strips in their original state. A layer interval crossed by a
// mip interval is a rectangle, even when its backing allocation is not linear.
template<class Region>
void split(Region& region, const Range& use, std::vector<Region>& rest)
{
    auto& r = region.range;
    auto keep = [&](std::uint64_t start, std::uint64_t end, std::uint32_t low, std::uint32_t high)
    {
        if (start < end && low < high)
            rest.push_back({{r.id, r.kind, start, end-start, low, high-low}, region.state});
    };
    const auto a = (std::max)(r.offset, use.offset);
    const auto b = (std::min)(r.offset+r.size, use.offset+use.size);
    const auto c = (std::max)(r.mip, use.mip);
    const auto d = (std::min)(r.mip+r.mips, use.mip+use.mips);
    keep(r.offset, a, r.mip, r.mip+r.mips);
    keep(b, r.offset+r.size, r.mip, r.mip+r.mips);
    keep(a, b, r.mip, c);
    keep(a, b, d, r.mip+r.mips);
    r = {r.id, r.kind, a, b-a, c, d-c};
}
} // namespace detail

inline void Planner::add(Range extent)
{
    if (!extent.id || !extent.size || !extent.mips ||
        !allocations.emplace(extent.id, Allocation{extent, {{extent, {}}}}).second)
        throw std::invalid_argument("invalid or duplicate allocation");
}

inline void Planner::buffer(Id id, std::uint64_t bytes)
{
    add(Range::buffer(id,0,bytes));
}

inline void Planner::image(Id id, std::uint32_t layers, std::uint32_t mips)
{
    add(Range::image(id,0,layers,0,mips));
}

inline void Planner::retire(Id id, std::uint64_t completedSubmission)
{
    const auto it = allocations.find(id);
    if (it == allocations.end())
        throw std::invalid_argument("unknown physical allocation");
    const auto pending = [=](const Event& e) { return e.submission > completedSubmission; };
    for (const auto& region : it->second.regions)
    {
        const auto& s = region.state;
        if (pending(s.writer) || std::any_of(s.readers.begin(), s.readers.end(), pending))
            throw std::invalid_argument("allocation still in flight");
    }
    allocations.erase(it);
}

inline void Planner::import(Use producer)
{
    if (!detail::writes(producer.access))
        throw std::invalid_argument("import requires a writer");
    record(0, std::span<const Use>(&producer,1), true);
}

inline void Planner::update(Region& region, Event event, Layout layout, bool importing, Step& step)
{
    auto& s = region.state;
    const auto& r = region.range;
    if (importing)
    {
        if (s.writer.version)
            throw std::invalid_argument("import overwrites tracked state");
        s.writer = event;
        s.layout = layout;
        return;
    }
    const bool transition = r.kind == Kind::image && layout != s.layout;
    // Detect feedback on the intersected portion only. Disjoint submissions
    // need no pairwise scan of all other allocations declared by this pass.
    if (s.writer.pass == event.pass ||
        ((detail::writes(event.access) || transition) &&
         std::any_of(s.readers.begin(),s.readers.end(),[&](const Event& e){ return e.pass == event.pass; })))
        throw std::invalid_argument("overlapping pass uses require separate passes");
    if (transition)
        step.transitions.push_back({r, s.layout, layout, event});
    if (detail::writes(event.access))
    {
        // Blending is a single attachment operation. Its WAW dependency
        // must make the prior color available to the destination read too.
        if (event.access==Access::colorAccumulate && !s.writer.version)
            throw std::invalid_argument("blending into undefined contents");
        if (event.version <= s.writer.version)
            throw std::invalid_argument("non-increasing write version");
        if (s.writer.version)
            step.edges.push_back({r, Hazard::WAW, s.writer, event});
        for (const auto& reader : s.readers)
            step.edges.push_back({r, Hazard::WAR, reader, event});
        s.readers.clear();
        s.writer = event;
    }
    else
    {
        if (event.version != s.writer.version)
            throw std::invalid_argument("uninitialized or stale read");
        // Keep the writer for each distinct consumer class. A read in one
        // stage cannot publish a shader store to a different consumer stage.
        if (transition)
        {
            for (const auto& reader : s.readers)
                step.edges.push_back({r, Hazard::RAR, reader, event});
            // These readers precede the transition. A later use of the same
            // class needs visibility in the new layout again.
            s.readers.clear();
        }
        // On this queue, a barrier covering the most recent use in one
        // stage/access class also covers all earlier uses of that class.
        auto found = std::find_if(s.readers.begin(), s.readers.end(), [&](const Event& e) {
            return e.stage == event.stage && e.access == event.access;
        });
        if (found == s.readers.end())
            step.edges.push_back({r, Hazard::RAW, s.writer, event});
        if (found == s.readers.end()) s.readers.push_back(event);
        else *found = event;
    }
    s.layout = layout;
}

inline Step Planner::step(std::uint64_t submission, std::span<const Use> uses)
{
    if (!submission || submission < lastSubmission || lastPass == UINT64_MAX)
        throw std::invalid_argument("invalid submission order");
    return record(submission, uses, false);
}

inline Step Planner::record(std::uint64_t submission, std::span<const Use> uses, bool importing)
{
    Step result;
    // Stage only touched allocations. A failed validation leaves every range
    // and the queue serial unchanged, including earlier uses in this pass.
    std::unordered_map<Id, std::vector<Region>> pending;
    pending.reserve(uses.size());
    const std::uint64_t pass = importing ? 0 : lastPass+1;
    for (const auto& use : uses)
    {
        const auto& r = use.range;
        auto it = allocations.find(r.id);
        if (it == allocations.end())
            throw std::invalid_argument("unknown physical allocation");
        const auto layout = detail::validate(use, it->second.extent);
        auto& regions = pending.try_emplace(r.id, it->second.regions).first->second;
        std::vector<Region> rest;
        for (auto& region : regions)
        {
            if (!detail::overlaps(r,region.range)) continue;
            if (r != region.range) detail::split(region,r,rest);
            update(region,{submission,pass,use.version,use.stage,use.access},layout,importing,result);
        }
        for (auto& untouched : rest) regions.push_back(std::move(untouched));
    }
    for (auto& [id,regions] : pending)
    {
        if (regions.size() > 1) coalesce(regions, allocations.at(id).extent);
        allocations.at(id).regions.swap(regions);
    }
    if (!importing)
    {
        lastPass = pass;
        lastSubmission = submission;
    }
    return result;
}

inline void Planner::coalesce(std::vector<Region>& regions, Range extent)
{
    // A complete replacement must not inherit the previous fragmentation.
    if (std::all_of(regions.begin()+1, regions.end(), [&](const Region& r) {
            return r.state == regions.front().state;
        }))
    {
        regions.front().range = extent;
        regions.resize(1);
        return;
    }

    // Merge adjacent equal-state intervals on each axis without expanding
    // potentially huge array or byte ranges into per-element records.
    auto sweep = [&](bool mipAxis) {
        std::sort(regions.begin(), regions.end(), [=](const Region& lhs, const Region& rhs) {
            const auto& a = lhs.range;
            const auto& b = rhs.range;
            if (mipAxis)
                return std::tie(a.offset,a.size,a.mip) < std::tie(b.offset,b.size,b.mip);
            return std::tie(a.mip,a.mips,a.offset) < std::tie(b.mip,b.mips,b.offset);
        });
        std::size_t n = 1;
        for (std::size_t i = 1; i < regions.size(); ++i)
        {
            auto& prev = regions[n-1];
            auto& a = prev.range;
            const auto& b = regions[i].range;
            if (prev.state == regions[i].state)
            {
                if (!mipAxis && a.mip == b.mip && a.mips == b.mips && a.offset+a.size == b.offset)
                {
                    a.size += b.size;
                    continue;
                }
                if (mipAxis && a.offset == b.offset && a.size == b.size && a.mip+a.mips == b.mip)
                {
                    a.mips += b.mips;
                    continue;
                }
            }
            if (i != n) regions[n] = std::move(regions[i]);
            ++n;
        }
        regions.resize(n);
    };
    sweep(false);
    if (extent.mips > 1) sweep(true);
}

inline std::vector<Step> Planner::plan(std::uint64_t submission, const render::Plan& order,
                                      std::span<const std::vector<Use>> bindings)
{
    // Recording a rejected logical graph must not advance the real queue.
    Planner trial = *this;
    std::vector<Step> steps;
    std::vector<const render::Step*> recorded(bindings.size(),nullptr);
    steps.reserve(order.size());
    for (const auto& pass : order)
    {
        if (pass.pass >= bindings.size() || recorded[pass.pass])
            throw std::invalid_argument("missing physical pass bindings");
        const auto& uses = bindings[pass.pass];
        if (uses.size() != pass.edges.size()+pass.outputs.size())
            throw std::invalid_argument("wrong physical binding count");
        for (std::size_t i = 0; i < pass.outputs.size(); ++i)
            if (!detail::producer(pass.outputs[i],uses[pass.edges.size()+i]))
                throw std::invalid_argument("incompatible physical output");
        steps.push_back(trial.step(submission, uses));
        for (const auto& edge : pass.edges)
        {
            if (edge.input >= pass.edges.size() || uses[edge.input].access != detail::consumer(edge.consumer) ||
                isBuffer(edge.consumer) != (uses[edge.input].range.kind == Kind::buffer))
                throw std::invalid_argument("missing or incompatible physical input");
            if (edge.producer == bindings.size())
            {
                // A write earlier in this graph cannot stand in for an import.
                const auto& input = uses[edge.input];
                for (const auto& region : allocations.at(input.range.id).regions)
                    if (detail::overlaps(region.range,input.range) && region.state.writer.version != input.version)
                        throw std::invalid_argument("import version changed within graph");
                continue;
            }
            if (edge.producer >= bindings.size() || !recorded[edge.producer] ||
                edge.output >= recorded[edge.producer]->outputs.size())
                throw std::invalid_argument("missing logical producer");
            const auto& src = bindings[edge.producer][recorded[edge.producer]->edges.size()+edge.output];
            const auto& dst = uses[edge.input];
            const auto& a = src.range;
            const auto& b = dst.range;
            if (src.version != dst.version || a.id != b.id || a.offset > b.offset ||
                a.offset+a.size < b.offset+b.size || a.mip > b.mip || a.mip+a.mips < b.mip+b.mips)
                throw std::invalid_argument("physical view does not match logical producer");
        }
        recorded[pass.pass] = &pass;
    }
    *this = std::move(trial);
    return steps;
}
} // namespace render::sync
