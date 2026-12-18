// SPDX-License-Identifier: GPL-3.0-or-later
#include "point_frame.h"
#include <iostream>

using namespace render;

static void check(bool valid)
{
    if (!valid)
        throw std::runtime_error("frame compiler test failed");
}

static void rejected(const std::vector<Pass>& passes, const std::string& why)
{
    try
    {
        compile(passes, {}, std::array{std::string{"out"}});
    }
    catch (const std::invalid_argument& e)
    {
        check(std::string(e.what()).find(why) != std::string::npos);
        return;
    }
    throw std::runtime_error("accepted invalid graph: " + why);
}

int main()
{
    using point::Op;
    auto sequence = [](const std::string& output) {
        std::vector<Op> ops;
        for (const auto& step : point::select(output))
            ops.push_back(static_cast<Op>(step.pass));
        return ops;
    };
    check(sequence("prepare") == std::vector{Op::prepare});
    check(sequence("readDepth") == std::vector{Op::prepare, Op::raster, Op::readDepth});
    check(sequence("resolve") == std::vector{Op::prepare, Op::raster, Op::resolve});
    check(sequence("readAll") == std::vector{Op::prepare, Op::raster, Op::resolve, Op::readAll});
    const auto plan = point::select("readAll");
    check(plan[1].edges.front().writer == Write::storageBuffer);
    check(plan[1].edges.front().consumer == Access::indirect);
    check(plan[2].edges.front().writer == Write::depth);
    check(plan[2].edges.front().consumer == Access::sample);
    check(plan[3].edges.front().consumer == Access::copyBuffer);

    const std::array passes{
        Pass{"out", {{"a", Access::sample}}, {}, {"readback"}},
        Pass{"unused", {}, {}},
        Pass{"readback", {{"a", Access::copyTexture}}, {}},
        Pass{"producer", {}, {{"a", Write::color}}}
    };
    const auto live = compile(passes, {}, std::array{std::string{"out"}, std::string{"producer"}});
    check(live.size()==3 && live[0].pass==3 && live[1].pass==2 && live[2].pass==0);

    const Pass sink{"out", {}, {}};
    rejected({sink, sink}, "ambiguous pass");
    rejected({sink, {"lost", {{"x", Access::sample}}, {}}}, "missing x");
    rejected({{"out", {{"a", Access::sample}}, {{"a", Write::depth}}}}, "feedback");
    rejected({{"out", {}, {}, {"p"}}, {"p", {}, {}, {"out"}}}, "cycle");
    rejected({{"out", {}, {}, {"lost"}}}, "unknown pass");
    rejected({sink, {"a", {}, {{"x", Write::color}}}, {"b", {}, {{"x", Write::depth}}}},
             "ambiguous resource");
    rejected({{"out", {{"x", Access::vertex}}, {}}, {"p", {}, {{"x", Write::depth}}}}, "type mismatch");
    rejected({{"out", {}, {{"x", Write::buffer}}}}, "import status");
    std::cout << "PASS output closures, access edges, ordering, pruning and invalid graphs\n";
}
