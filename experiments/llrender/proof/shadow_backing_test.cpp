// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++20 -O2 -Wall -Wextra -Werror shadow_backing_test.cpp -o shadow_backing_test
#include "../../../indra/newview/llshadowbacking.h"
#include <cstdlib>
#include <iostream>
#include <set>
#include <utility>

namespace
{
using namespace llshadowpages;
constexpr auto guard = llprojectorpool::kCellGuard;
constexpr uint64_t buddyBytes = 8192ull * 8192 * 24;
constexpr uint64_t slabPixels = 2176ull * 2176;
constexpr uint64_t budget = 16303ull << 19;
static_assert(pitch == 544 && interior == 512 && slab == 2176 && slots == 16);

void check(bool valid, int line)
{
    if (valid) return;
    std::cerr << "Backing check failed on line " << line << '\n';
    std::exit(1);
}
#define REQUIRE(test) check((test),__LINE__)

struct Driver
{
    Backing pages;
    std::array<std::set<std::pair<uint32_t,uint32_t>>,4> mapped;
    std::size_t failMap = 4, failUnmap = 4;
    unsigned calls = 0;

    explicit Driver(bool single, uint64_t limit = budget)
        : pages(32768,8192,limit,single) {}

    void audit() const
    {
        uint64_t total = buddyBytes;
        std::set<std::pair<uint32_t,uint32_t>> charged;
        for (std::size_t i = 0; i < mapped.size(); ++i)
        {
            const auto pixels = slabPixels * mapped[i].size();
            REQUIRE(uint64_t(pages.rows(i)) * 128 == 8192ull*8192 + pixels);
            total += pixels * (i < 2 ? 4 : 8);
            charged.insert(mapped[i].begin(),mapped[i].end());
        }
        REQUIRE(pages.committedBytes() == total && pages.resident() == charged.size());
    }

    bool change(const Rect& bounds, bool enable)
    {
        const bool ok = pages.changeSlab(bounds,enable,[&](std::size_t i, const Rect& r, bool on) {
            REQUIRE(i < mapped.size() && (!pages.single() || i == 1 || i == 3));
            REQUIRE(r == bounds && r.size == 2176 && pages.outside(r));
            ++calls;
            if (i == (on ? failMap : failUnmap)) return false;
            if (on) REQUIRE(mapped[i].emplace(r.x,r.y).second);
            else REQUIRE(mapped[i].erase({r.x,r.y}) == 1);
            return true;
        });
        audit();
        return ok;
    }
    bool take(unsigned count, Group& out, unsigned padding = guard)
    {
        return pages.take(count,padding,out,[&](const Rect& r, bool on) { return change(r,on); });
    }
    void trim()
    {
        pages.trim([&](const Rect& r, bool on) { return change(r,on); });
    }
};

void capacity()
{
    Driver pair(false), single(true);
    for (auto* d : {&pair,&single})
    {
        d->audit();
        REQUIRE(d->pages.blocks.size() == 61 && d->pages.committedBytes() == buddyBytes);
        REQUIRE(!d->pages.direct({0,0,8192}) && !d->change({0,0,8192},true) && !d->calls);
    }
    std::vector<Rect> used;
    Group a{}, b{};
    for (unsigned i = 0; i < 129+202; ++i)
    {
        const unsigned n = i < 129 ? 6 : 1;
        const auto padding = n == 6 || (i % 2) ? guard : 0u;
        REQUIRE(pair.take(n,a,padding) && single.take(n,b,padding) && a == b);
        for (unsigned j = 0; j < n; ++j)
        {
            REQUIRE(!pair.pages.direct(a[j]) && single.pages.direct(b[j]));
            REQUIRE(a[j].size == 512+2*padding);
            used.push_back(a[j]);
        }
        if (used.size() == 59*slots)
        {
            REQUIRE(pair.pages.committedBytes() == 7930ull*1048576+131072);
            REQUIRE(single.pages.committedBytes() == buddyBytes+59*slabPixels*12);
            REQUIRE(pair.pages.committedBytes()-single.pages.committedBytes() == 3197ull*1048576+65536);
        }
    }
    REQUIRE(used.size() == 976 && pair.calls == 244 && single.calls == 122);
    REQUIRE(!pair.take(1,a) && !single.take(1,b));
    for (auto* d : {&pair,&single})
    {
        REQUIRE(!d->change(d->pages.blocks[0].bounds,false)); // live slots cannot be released
        for (auto r : used) REQUIRE(d->pages.give(r));
        d->trim();
        REQUIRE(d->pages.committedBytes() == buddyBytes && !d->pages.resident());
        REQUIRE(d->take(6,a) && a.front() == used.front());
    }
}

void failures(bool single)
{
    for (std::size_t i = 0; i < 4; ++i)
    {
        if (single && i % 2 == 0) continue;
        Driver d(single,buddyBytes + 2*bytes);
        Group cube{};
        REQUIRE(d.take(6,cube) && d.take(6,cube));
        const auto first = d.pages.committedBytes();
        const auto old = cube;
        d.failMap = i;
        REQUIRE(!d.take(6,cube) && cube == old && d.pages.blocks[0].used == 0xfff);
        REQUIRE(d.pages.committedBytes() == first && !d.pages.blocks[1].quarantined);
        d.failMap = 4;
        REQUIRE(d.take(6,cube));
        for (auto r : cube) REQUIRE(d.pages.give(r));
        d.failUnmap = i;
        d.trim();
        REQUIRE(d.pages.blocks[1].quarantined && !d.pages.blocks[1].resident);
        REQUIRE(d.pages.committedBytes() == first+slabPixels*(i < 2 ? 4 : 8));
        REQUIRE(!d.take(6,cube));
    }
    Driver failed(single,buddyBytes+bytes);
    failed.failMap = 3;
    failed.failUnmap = 1;
    Group cube{};
    REQUIRE(!failed.take(6,cube) && failed.pages.blocks[0].quarantined);
    REQUIRE(failed.pages.committedBytes() == buddyBytes+slabPixels*4);
    failed.failMap = failed.failUnmap = 4;
    REQUIRE(!failed.take(1,cube));
}
}

int main()
{
    capacity();
    failures(false);
    failures(true);
    std::cout << "PASS 976 identical slots, 59 slabs save 3197.0625 MiB, rollback and quarantine\n";
}
