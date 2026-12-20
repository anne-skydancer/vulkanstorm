// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/llrender/llmeshsupply.h"
#include <iostream>
#include <stdexcept>
#include <thread>

namespace
{
void check(bool valid) { if (!valid) throw std::runtime_error("M5 mesh supply mismatch"); }
struct Entry
{
    unsigned name;
    llmesh::Receipt mReceipt;
};

unsigned allocations{}, releases{};
std::uint32_t allocate(std::uint32_t bytes) noexcept
{
    ++allocations;
    return bytes == 256 ? 101 : 0;
}
llmesh::Receipt detach(std::uint32_t name) noexcept
{
    ++releases;
    return name == 101 ? llmesh::Receipt{8,5} : llmesh::Receipt{};
}

void run()
{
    std::list<Entry> entries;
    const auto take = [&] {
        const auto found = llmesh::oldestReady(entries);
        if (found == entries.end()) return 0u;
        const auto name = found->name;
        entries.erase(found);
        return name;
    };
    const auto inactive = [] {
        return !llmesh::active && !llmesh::allocate(256) && !llmesh::detach(101).serial;
    };
    check(inactive() && !take());
    entries.push_front({12,llmesh::detach(12)});
    entries.push_front({13,llmesh::detach(13)});
    check(take() == 12 && take() == 13 && entries.empty());

    llmesh::Supply supply{8,2,allocate,detach};
    llmesh::active = &supply;
    bool isolated{};
    std::thread worker([&] { isolated = inactive(); });
    worker.join();
    check(isolated && !allocations && !releases);
    check(llmesh::allocate(256) == 101 && !llmesh::allocate(128) && allocations == 2);
    entries.push_front({101,llmesh::detach(101)});
    entries.push_front({102,{8,3}});
    entries.push_front({103,llmesh::detach(103)});
    entries.push_front({104,{8,2}});
    check(releases == 2 && take() == 103 && take() == 104 && !take());
    check(entries.size() == 2 && entries.back().name == 101 && entries.front().name == 102);
    supply.completed = 3;
    check(take() == 102 && !take());

    // No earlier device's receipt can be retired by a larger serial from
    // a different device. Untagged entries remain usable without a supply.
    llmesh::Supply other{9,500,allocate,detach};
    llmesh::active = &other;
    check(!take());
    llmesh::active = nullptr;
    entries.push_front({105,llmesh::detach(105)});
    check(inactive() && take() == 105 && !take());
    llmesh::active = &supply;
    supply.completed = 5;
    check(take() == 101 && entries.empty());
    llmesh::active = nullptr;
    check(inactive() && allocations == 2 && releases == 2);
}
}

int main()
{
    try
    {
        run();
        std::cout << "PASS M5 mesh supply, thread isolation, oldest eligible, completion and epoch\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
