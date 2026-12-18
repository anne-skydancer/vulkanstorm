// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A pass describes a transformation on named, single-writer resource versions.
// Names are used only during compilation. Execution uses dense indices.
#include <cstddef>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace render
{
enum class Write { buffer, texture, storageBuffer, storageImage, color, depth };
enum class Access { storage, vertex, index, indirect, sample, image, copyBuffer, copyTexture };

struct Version
{
    std::string name;
    Write writer;
};

struct Input
{
    std::string name;
    Access access;
};

struct Pass
{
    std::string name;
    std::vector<Input> reads;
    std::vector<Version> writes;
    // Explicit sequencing for observable effects without a data edge.
    std::vector<std::string> after{};
};

struct Edge
{
    std::size_t producer;
    Write writer;
    Access consumer;
    std::size_t input; // index in this pass's reads
    std::size_t output = 0; // index in the producer's writes, or in the imports
};

struct Step
{
    std::size_t pass;
    std::vector<Edge> edges;
    std::vector<Write> outputs{};
};

using Plan = std::vector<Step>;

inline bool isBuffer(Access a)
{
    return a == Access::storage || a == Access::vertex || a == Access::index ||
           a == Access::indirect || a == Access::copyBuffer;
}

// Imports are ready on entry. A producer equal to passes.size() denotes an import.
// Passes with side effects must be explicit roots or predecessors of a root.
// This first compiler never aliases versions. Entire images/buffers are its units.
inline Plan compile(std::span<const Pass> passes,
                    std::span<const Version> imports,
                    std::span<const std::string> roots)
{
    if (roots.empty())
        throw std::invalid_argument("missing output pass");

    struct Source { std::size_t pass; Write writer; std::size_t output; };
    const auto external = passes.size();
    std::unordered_map<std::string, Source> sources;
    std::unordered_map<std::string, std::size_t> names;
    auto declare = [&](const Version& v, std::size_t index, std::size_t output) {
        const bool imported = v.writer == Write::buffer || v.writer == Write::texture;
        if (imported != (index == external))
            throw std::invalid_argument("incorrect import status for " + v.name);
        if (v.name.empty() || !sources.emplace(v.name, Source{index, v.writer, output}).second)
            throw std::invalid_argument("ambiguous resource version " + v.name);
    };
    for (std::size_t j = 0; j < imports.size(); ++j)
        declare(imports[j], external, j);
    for (std::size_t i = 0; i < passes.size(); ++i)
    {
        const auto& p = passes[i];
        if (p.name.empty() || !names.emplace(p.name, i).second)
            throw std::invalid_argument("ambiguous pass " + p.name);
        for (std::size_t j = 0; j < p.writes.size(); ++j)
            declare(p.writes[j], i, j);
    }
    auto findPass = [&](const std::string& name) {
        auto it = names.find(name);
        if (it == names.end())
            throw std::invalid_argument("unknown pass " + name);
        return it->second;
    };

    // Resolve every edge before pruning. An invalid optional path must fail at
    // compilation, not at the first frame in which the user requests it.
    std::vector<std::vector<std::size_t>> before(passes.size());
    std::vector<std::vector<Edge>> edges(passes.size());
    for (std::size_t i = 0; i < passes.size(); ++i)
    {
        const auto& p = passes[i];
        for (std::size_t j = 0; j < p.reads.size(); ++j)
        {
            const auto& input = p.reads[j];
            auto it = sources.find(input.name);
            if (it == sources.end())
                throw std::invalid_argument(p.name + " missing " + input.name);
            const auto [producer, writer, output] = it->second;
            if (producer == i)
                throw std::invalid_argument(p.name + " feedback on " + input.name);
            if (isBuffer(input.access) != (writer == Write::buffer || writer == Write::storageBuffer))
                throw std::invalid_argument(p.name + " type mismatch on " + input.name);
            if (producer != external)
                before[i].push_back(producer);
            edges[i].push_back({producer, writer, input.access, j, output});
        }
        for (const auto& pred : p.after)
            before[i].push_back(findPass(pred));
    }

    // Stable topological order. Visit predecessors in declaration order within
    // each pass, independent of hash iteration order or the order of requested roots.
    enum class State { unseen, active, done };
    std::vector<State> state(passes.size());
    std::vector<std::size_t> order;
    auto visit = [&](auto& self, std::size_t i) -> void {
        if (state[i] == State::active)
            throw std::invalid_argument("pass cycle through " + passes[i].name);
        if (state[i] == State::done)
            return;
        state[i] = State::active;
        for (auto pred : before[i])
            self(self, pred);
        state[i] = State::done;
        order.push_back(i);
    };
    for (std::size_t i = 0; i < passes.size(); ++i)
        visit(visit, i);

    std::vector<bool> live(passes.size());
    for (const auto& name : roots)
        live[findPass(name)] = true;
    for (auto it = order.rbegin(); it != order.rend(); ++it)
        if (live[*it])
            for (auto pred : before[*it])
                live[pred] = true;
    Plan result;
    result.reserve(passes.size());
    for (auto i : order)
    {
        if (!live[i]) continue;
        result.push_back({i, std::move(edges[i])});
        for (const auto& v : passes[i].writes)
            result.back().outputs.push_back(v.writer);
    }
    return result;
}
} // namespace render
