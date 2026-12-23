// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone test of the production page planner. The optional text stream
// lets the offscreen GL fixture submit real batches before publication.
#include "llpointshadowpages.h"
#include <iostream>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>

namespace
{
using namespace llshadowpages::native;

void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

// Exercise the exact production selection and completion path. A point
// pin key must never be unpacked as a projector or alias the same row.
void sharedSchedule()
{
    using namespace llprojectorpool;
    using llshadowpages::CubeWork;
    CubeWork cube;
    FrameLedger ledger;
    StaticItem spot;
    spot.key = 0;
    spot.pending = true;
    spot.last_cpu_ms = .4f;
    spot.cam_dist = 2.f;
    ledger.begin(18);
    cube.moved(18);
    auto point = cube.request(0,18,1.f);
    auto picks = selectFrame({spot,point},{},ledger.left(kFrameCapMs),kAvatarDrawsMax,ledger.untouched());
    check(picks.fixed.size()==2 && unpackPool(picks.fixed[0])==CubeWork::pool &&
          unpackPool(picks.fixed[1])==0 && unpackKey(picks.fixed[0])==unpackKey(picks.fixed[1]),
          "point and projector keys overlap");
    check(!cube.published && cube.pending==63 && point.never_drawn, "partial cold cube visible");
    check(cube.needsBase(true) && !cube.needsBase(false), "missing receiver base or forced offscreen work");
    check(cube.finish(1.13f,ledger)==6 && cube.published, "cold publication");
    check(!cube.needsBase(true), "already visible cube redrawn");
    check(!mayRunPick(ledger.left(kFrameCapMs),false,false,false), "projector spent point budget twice");
    ledger.begin(18);
    check(ledger.left(kFrameCapMs)<0.f && !ledger.untouched(), "second view reset the budget");
    ledger.begin(19);
    check(cube.finish(1.f,ledger)==0 && ledger.untouched(), "idle cube charged");
    check(!cube.request(0,19,1.f).pending, "unchanged cube scheduled");
    cube.invalidate(1u<<3,19);
    cube.invalidate(1u<<3,20);
    check(!cube.needsBase(true), "incremental caster edits bypassed budget");
    point = cube.request(0,21,1.f);
    check(cube.published && point.age_frames==2 && !point.never_drawn, "pending edit lost published generation or age");
    check(point.last_cpu_ms>.18f && point.last_cpu_ms<.20f, "cost did not scale with affected faces");
    cube.invalidate(1u<<4,21);
    check(cube.finish(.42f,ledger)==2 && cube.pending==0, "dirty faces lost or duplicated");
    cube.moved(21);
    cube.moved(22);
    check(cube.needsBase(true) && !cube.needsBase(false), "moved light had no current receiver base");
    point = cube.request(0,22,1.f);
    check(!cube.published && !point.never_drawn && point.age_frames==1 && cube.pending==63,
          "moving lamp jumped cold queue or exposed an obsolete pose");
    picks = selectFrame({point},{},ledger.left(kFrameCapMs),kAvatarDrawsMax,ledger.untouched());
    check(picks.fixed.empty(), "over-budget point ran after another pick");
    ledger.begin(23);
    picks = selectFrame({point},{},ledger.left(kFrameCapMs),kAvatarDrawsMax,ledger.untouched());
    check(picks.fixed.size()==1, "expensive point cannot make progress");

    // Opposite workload. A projector consumes the cap while a point is
    // pending. The next display must retain the exact invalidation.
    ledger.add(kFrameCapMs);
    check(!mayRunPick(ledger.left(kFrameCapMs),false,false,false), "point spent projector budget twice");
    ledger.begin(24);
    check(cube.finish(.55f,ledger)==6 && cube.published, "point did not recover");
    for (unsigned frame = 25; frame < 625; ++frame)
    {
        ledger.begin(frame);
        point = cube.request(0,frame,1.f);
        const auto idle = selectFrame({point},{},kFrameCapMs,kAvatarDrawsMax,true);
        check(idle.fixed.empty() && idle.dynamic.empty() && cube.published, "clean room refreshed");
    }
    cube.invalidate(CubeWork::all,625);
    check(cube.published && !cube.needsBase(true), "whole-room dirt treated as a light move");
    ledger.begin(626);
    // Cold and moving receivers cannot be handed to the unshadowed list.
    // Both are payable once. No unrelated static work can then make use
    // of the first-item exception, even on a second view in this display.
    CubeWork cold;
    cold.moved(626);
    cube.moved(626);
    for (auto* lamp : {&cold, &cube})
    {
        check(lamp->needsBase(true) && lamp->finish(.64f,ledger)==6, "incomplete visible cube");
        check(lamp->published && !lamp->needsBase(true), "duplicate mandatory repair");
    }
    ledger.begin(626);
    check(ledger.left(kFrameCapMs)<0 && !mayRunPick(ledger.left(kFrameCapMs),false,true,ledger.untouched()),
          "first fill lost its charge");
    std::cout << "shared point and projector budget, intervening edits and 600 idle displays passed\n";
}

void stream()
{
    std::optional<Cache> cache;
    std::string op;
    while (std::cin >> op)
    {
        if (op == "faces")
        {
            float p[16], m[16], radius;
            for (float& x : p) std::cin >> x;
            for (float& x : m) std::cin >> x;
            std::cin >> radius;
            std::cout << receiverFaces(p, m, radius) << std::endl;
        }
        else if (op == "start")
        {
            unsigned n, w;
            std::cin >> n >> w;
            cache.emplace(n, w);
            std::cout << cache->width() << ' ' << cache->height() << std::endl;
        }
        else if (op == "step" && cache)
        {
            unsigned limit;
            uint64_t completed;
            Demand d;
            auto& g = d.stamp.generation;
            std::cin >> d.stamp.submission >> completed >> g.content >> limit;
            for (float& x : g.origin) std::cin >> x;
            std::cin >> g.radius;
            for (auto& f : d.rows)
                for (auto& row : f) std::cin >> row;
            d.complete = true;
            const auto response = cache->resolve(d.stamp, d, {limit, limit}, completed, [](const Batch& b)
            {
                std::cout << "plan " << b.bank << ' ' << b.area << ' ' << b.draws.size();
                for (const auto& draw : b.draws)
                {
                    const auto write = [](Region r)
                    {
                        std::cout << ' ' << r.x0 << ' ' << r.y0 << ' ' << r.x1 << ' ' << r.y1;
                    };
                    std::cout << ' ' << draw.face;
                    write(draw.crop);
                    std::cout << ' ' << b.faces[draw.face].dx << ' ' << b.faces[draw.face].dy
                              << ' ' << draw.copies.size();
                    for (Region c : draw.copies) write(c);
                }
                std::cout << std::endl;
                bool ok = false;
                std::cin >> ok;
                return ok;
            });
            std::cout << "result " << int(response);
            for (unsigned face = 0; face < 6; ++face)
            {
                unsigned bank;
                int x, y;
                if (cache->lookup(d.stamp, face, bank, x, y))
                    std::cout << ' ' << bank << ' ' << x << ' ' << y;
                else std::cout << " -1 -1 -1";
            }
            std::cout << std::endl;
        }
        else throw std::runtime_error("unknown command");
        check(bool(std::cin), "incomplete command");
    }
}

// Model both banks and check every demanded 16x16 block, including guards.
// The generation and virtual coordinates are the depth payload. A failed
// write still modifies storage, and its fence still protects that storage.
struct Storage
{
    struct Cell
    {
        Generation generation{};
        int face = -1, x = -1, y = -1;
        uint64_t last = 0;
    };
    Cache cache;
    std::vector<Cell> cells;
    unsigned draws = 0;
    unsigned area = 0;
    unsigned checked = 0;

    Storage(unsigned capacity, unsigned width) : cache(capacity, width)
    {
        check(cache.width()*cache.height() <= int(capacity)*160*160, "storage budget");
        cells.resize(2 * cache.width() * cache.height() / (quantum * quantum));
    }
    Cell& slot(unsigned bank, int x, int y)
    {
        const int w = cache.width()/quantum, h = cache.height()/quantum;
        check(bank < 2 && x >= 0 && x < w && y >= 0 && y < h, "address outside bank");
        return cells[(bank*h + y)*w + x];
    }

    Result display(const Demand& d, Budget limit, uint64_t completed, bool success = true)
    {
        area = draws = 0;
        auto submit = [&](const Batch& b)
        {
            check(!b.draws.empty() && b.draws.size() <= limit.draws, "draw budget");
            unsigned bank;
            int x, y;
            check(!cache.lookup(d.stamp, 0, bank, x, y), "early publication");
            for (const Draw& draw : b.draws)
            {
                ++draws;
                area += draw.crop.area();
                const Window& w = b.faces[draw.face];
                check(w.source.contains(draw.crop) && !draw.copies.empty(), "invalid raster window");
                for (const auto& r : draw.copies)
                {
                    check(draw.crop.contains(r) && !r.empty(), "copy outside draw");
                    for (int j = r.y0; j < r.y1; ++j)
                        for (int i = r.x0; i < r.x1; ++i)
                        {
                            auto& c = slot(b.bank, i+w.dx, j+w.dy);
                            check(c.last <= completed, "overwrote a reader or pending write");
                            c = {d.stamp.generation, draw.face, i, j, d.stamp.submission};
                        }
                }
            }
            check(area == b.area && area <= limit.pages * 100, "raster budget");
            return success;
        };
        const Result result = cache.resolve(d.stamp, d, limit, completed, submit);
        for (int f = 0; f < 6; ++f)
        {
            unsigned bank = 0;
            int x = 0, y = 0;
            const bool mapped = cache.lookup(d.stamp, f, bank, x, y);
            const auto& rows = d.rows[f];
            const bool used = std::any_of(rows.begin(), rows.end(), [](auto r){ return r != 0; });
            check(mapped == (used && result == Result::Ready), "incomplete or stale publication");
            if (!mapped) continue;
            check(x % quantum == 0 && y % quantum == 0, "unaligned publication");
            for (int row = 0; row < bins; ++row)
                for (int col = 0; col < bins; ++col)
                    if (rows[row] & (1u << col))
                        for (int j = row; j < row+3; ++j)
                            for (int i = col; i < col+3; ++i)
                            {
                                auto& c = slot(bank, i+x/quantum, j+y/quantum);
                                check(c.face == f && c.x == i && c.y == j &&
                                      c.generation == d.stamp.generation, "wrong generation or guard");
                                c.last = d.stamp.submission;
                                ++checked;
                            }
        }
        return result;
    }
};

void transactions()
{
    Storage s(13, 38);
    Demand d{{{42, 1, {0, 0, 1}, 10}, 1}, {}, true};
    d.rows[0][0] = 1;
    d.rows[0][31] = 1u << 31;
    check(s.display(d, {1, 1}, 0) == Result::OverBudget, "no split budget");
    ++d.stamp.submission;
    check(s.display(d, {2, 1}, 0) == Result::Ready && s.draws == 2, "split distant corners");
    ++d.stamp.submission;
    check(s.display(d, {}, 0) == Result::Ready && !s.draws, "fixed cache hit");
    ++d.stamp.submission;
    d.rows[0][12] = 1u << 12;
    check(s.display(d, {1, 1}, 1, false) == Result::Failed, "failed expansion");
    ++d.stamp.submission;
    check(s.display(d, {1, 1}, 2) == Result::Busy, "failed write still pending");
    ++d.stamp.submission;
    check(s.display(d, {1, 1}, 4) == Result::Ready, "retry expansion");
    ++d.stamp.submission;
    d.stamp.generation.origin[0] += .18f;
    check(s.display(d, {3, 1}, 4) == Result::Ready && s.draws == 3, "motion replacement");
    ++d.stamp.submission;
    d.stamp.generation.origin[1] -= .07f;
    check(s.display(d, {3, 1}, 4) == Result::Busy, "old bank still in flight");
    ++d.stamp.submission;
    check(s.display(d, {3, 1}, 6, false) == Result::Failed, "failed replacement");
    ++d.stamp.submission;
    check(s.display(d, {3, 1}, 6) == Result::Busy, "failed bank not reusable");
    ++d.stamp.submission;
    check(s.display(d, {3, 1}, 7) == Result::Ready, "retired bank reusable");
    ++d.stamp.submission;
    ++d.stamp.generation.content;
    check(s.display(d, {3, 1}, 9) == Result::Ready && s.draws, "caster invalidation");
    ++d.stamp.submission;
    d.stamp.generation.radius += 1;
    check(s.display(d, {}, 12) == Result::OverBudget, "radius invalidation");
    ++d.stamp.submission;
    d.complete = false;
    check(s.display(d, {3, 1}, 13) == Result::Uncertain, "unknown coverage");
    d.complete = true;
    const auto old = d.stamp;
    ++d.stamp.submission;
    check(s.cache.resolve(old, d, {3,1}, 13, [](const Batch&){ return true; }) == Result::Uncertain,
          "stale votes");
    d.rows = {};
    check(s.display(d, {}, 13) == Result::Empty, "empty coverage");
    ++d.stamp.submission;
    d.rows[0].fill(~0u);
    d.rows[1].fill(~0u);
    check(s.display(d, {2, 24}, 14) == Result::Capacity, "insufficient storage");
    Storage pan(1, 10);
    d.rows = {};
    d.rows[2][0] = 1u;
    check(pan.display(d, {1, 1}, 14) == Result::Ready, "first narrow window");
    d.rows[2][0] = 0;
    d.rows[2][31] = 1u << 31;
    ++d.stamp.submission;
    check(pan.display(d, {1, 1}, 14) == Result::Ready, "full camera turn repacks in spare bank");
    d.rows[2][31] = 0;
    d.rows[2][0] = 1u;
    ++d.stamp.submission;
    check(pan.display(d, {1, 1}, 14) == Result::Busy, "pan respects in-flight readers");
    ++d.stamp.submission;
    check(pan.display(d, {1, 1}, 16) == Result::Ready, "pan resumes on retirement");
    std::cout << "checked " << s.checked << " guarded blocks through retries and replacement\n";
}

void randomized()
{
    std::mt19937 rng(941);
    Storage s(13, 38);
    Demand d{{{41, 5, {10, 0, 1}, 5}, 0}, {}, true};
    unsigned ready = 0, failed = 0;
    for (unsigned i = 0; i < 2500; ++i)
    {
        ++d.stamp.submission;
        if (!(i % 5))
        {
            d.stamp.generation.origin[1] += .18f;
            d.rows = {};
            for (unsigned f = 0; f < 6; ++f)
                d.rows[f][4+4*(f%5)] = 1u << (4+4*(f%4));
        }
        if (!(i % 11)) ++d.stamp.generation.content;
        for (unsigned j = 0; j < 5; ++j)
        {
            unsigned f = rng()%6, x = rng()%8 + 4*(f%4), y = rng()%8 + 4*(f%5);
            d.rows[f][y] |= 1u << x;
        }
        auto result = s.display(d, {8,8}, i > 2 ? i-2 : 0, i%19 != 0);
        if (result == Result::Ready) ++ready;
        if (result == Result::Failed) ++failed;
    }
    std::cout << "checked " << s.checked << " guarded blocks in " << ready
              << " published batches and " << failed << " injected failures\n";
    check(ready > 1500 && failed > 50, "inactive randomized controls");
}

void projections()
{
    const std::array<float, 16> perspective{
        1,0,0,0, 0,1.5f,0,0, 0,0,-1.001f,-1, 0,0,-.10005f,0};
    std::array<float, 16> m{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    check(receiverFaces(perspective.data(), m.data(), 4) == 63, "near eye");
    m[12] = -11;
    m[14] = 8;
    check(receiverFaces(perspective.data(), m.data(), 4) != 63, "inactive side plane");
    check(receiverFaces(nullptr, m.data(), 4) == 63, "no projection");
    check(receiverFaces(perspective.data(), m.data(), 0) == 63, "no radius");
    for (int k : {1, 2, 4, 6, 11, 12, 15})
    {
        auto p = perspective;
        p[k] += .125f;
        check(receiverFaces(p.data(), m.data(), 4) == 63, "unrecognized projection");
    }
    m[0] = 2;
    check(receiverFaces(perspective.data(), m.data(), 4) == 63, "nonrigid transform");
    m[0] = std::numeric_limits<float>::quiet_NaN();
    check(receiverFaces(perspective.data(), m.data(), 4) == 63, "nonfinite transform");

    // Independent screen rays, including the NDC boundaries. Pick a
    // receiver at the ray, then offset by the worst-case bias. Keep every
    // potentially sampled face, even a tie on a two- or three-face seam.
    unsigned checked = 0, reduced = 0;
    std::mt19937 rng(1107);
    std::uniform_real_distribution<float> unit(-1.f, 1.f);
    for (int i = 0; i < 30000; ++i)
    {
        auto p = perspective;
        p[0] += .7f*unit(rng);
        p[5] += unit(rng);
        p[8] = .25f*unit(rng);
        p[9] = .25f*unit(rng);
        const float u = i%2 ? unit(rng) : (i%4 ? 1.f : -1.f);
        const float v = i%3 ? unit(rng) : (i%5 ? 1.f : -1.f);
        const float depth = 1.f + 40.f*std::abs(unit(rng));
        float eye[] = {depth*(u+p[8])/p[0], depth*(v+p[9])/p[5], -depth};
        const float radius = 4;
        const float angle = 3.14f*unit(rng), c = std::cos(angle), s = std::sin(angle);
        m = {c,s,0,0, -s,c,0,0, 0,0,(i%7 ? 1.f : -1.f),0, 0,0,0,1};
        float q[] = {unit(rng), unit(rng), unit(rng)};
        if (i%4 == 0) q[1] = -q[0];
        if (i%8 == 0) q[2] = q[0];
        for (int k = 0; k < 3; ++k)
        {
            q[k] *= radius*.55f;
            m[12+k] = q[k] - (m[k]*eye[0] + m[4+k]*eye[1] + m[8+k]*eye[2]);
            if (i%8) q[k] += unit(rng)*.025f;
        }
        const auto mask = receiverFaces(p.data(), m.data(), radius);
        const float largest = std::max({std::abs(q[0]),std::abs(q[1]),std::abs(q[2])});
        if (largest <= .05f) continue;
        if (mask != 63) ++reduced;
        for (int k = 0; k < 3; ++k)
            if (std::abs(q[k]) == largest)
            {
                const int face = k == 0 ? (q[k] > 0 ? 1 : 2) :
                                 k == 1 ? (q[k] > 0 ? 3 : 4) : (q[k] > 0 ? 5 : 0);
                check(mask & (1u << face), "reachable shadow face omitted");
                ++checked;
            }
    }
    check(reduced > 1000, "inactive frustum reduction");
    std::cout << "checked " << checked << " face witnesses with " << reduced << " reduced masks\n";
}
}

int main(int argc, char** argv)
{
    try
    {
        if (argc == 2 && std::string(argv[1]) == "--stream") stream();
        else
        {
            sharedSchedule();
            transactions();
            randomized();
            projections();
        }
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
