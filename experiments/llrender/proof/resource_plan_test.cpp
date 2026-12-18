// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/resource_plan.h"
#include <array>
#include <iostream>
#include <random>

namespace
{
using namespace render::sync;

void check(bool valid, const char* message)
{
    if (!valid) throw std::runtime_error(message);
}

template<class Fn>
void rejected(Fn fn)
{
    try { fn(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid physical plan accepted");
}

Use upload(Range r, std::uint64_t version)
{
    return {r,version,Stage::transfer,Access::transferWrite};
}

Use sample(Range r, std::uint64_t version)
{
    return {r,version,Stage::fragment,Access::sample};
}

Use uniform(Range r, std::uint64_t version)
{
    return {r,version,Stage::fragment,Access::uniform};
}

Use copy(Range r, std::uint64_t version)
{
    return {r,version,Stage::transfer,Access::transferRead};
}

void oneEdge(const Step& step, Hazard hazard, Range range, Event before, Event after)
{
    check(step.edges.size()==1,"unexpected edge count");
    const auto& edge = step.edges[0];
    check(edge.hazard==hazard && edge.range==range && edge.before==before && edge.after==after,
          "wrong edge or producer");
}

void oneTransition(const Step& step, Range range, Layout before, Layout after)
{
    check(step.transitions.size()==1,"unexpected layout transition count");
    const auto& tr = step.transitions[0];
    check(tr.range==range && tr.before==before && tr.after==after,"wrong image layout");
}

void lighting()
{
    Planner queue;
    queue.image(10);
    queue.image(11);
    queue.buffer(12,256);
    const auto base = Range::image(10);
    rejected([&]{queue.step(1,{{base,1,Stage::colorOutput,Access::colorAccumulate}});});
    const auto output = Range::image(11);
    const auto params = Range::buffer(12,64,96);
    const auto write = queue.step(1,{upload(base,1),upload(params,1)});
    check(write.edges.empty(),"new storage has no previous owner");
    oneTransition(write,base,Layout::undefined,Layout::transferDst);
    const auto draw = queue.step(1,{sample(base,1),uniform(params,1),
                                     {output,1,Stage::colorOutput,Access::colorWrite}});
    check(draw.edges.size()==2 && draw.transitions.size()==2,"lighting inputs");
    check(draw.edges[0].range==base && draw.edges[0].hazard==Hazard::RAW &&
          draw.edges[0].after.access==Access::sample,"missing texture upload dependency");
    check(draw.edges[1].range==params && draw.edges[1].after.stage==Stage::fragment &&
          draw.edges[1].after.access==Access::uniform,"missing uniform input");
    const auto readback = queue.step(1,{copy(output,1)});
    oneEdge(readback,Hazard::RAW,output,{1,2,1,Stage::colorOutput,Access::colorWrite},
            {1,3,1,Stage::transfer,Access::transferRead});
    oneTransition(readback,output,Layout::color,Layout::transferSrc);
    const auto next = queue.step(2,{upload(params,2),upload(base,2),
                                     {output,2,Stage::colorOutput,Access::colorWrite}});
    check(next.edges.size()==6 && next.transitions.size()==2,"cross-frame reuse");
    for (const auto& edge : next.edges)
        check(edge.before.submission==1 && edge.after.submission==2 &&
              edge.after.pass==4 && edge.before.version==1 && edge.after.version==2,
              "lost cross-submission provenance");
    check(next.edges[4].hazard==Hazard::WAW && next.edges[5].hazard==Hazard::WAR &&
          next.edges[5].before.access==Access::transferRead,"readback before attachment reuse");
    rejected([&]{queue.step(2,{sample(base,1)});});
    rejected([&]{queue.step(1,{sample(base,2)});});
}

void importsAndReadChains()
{
    Planner queue;
    queue.buffer(1,1024);
    const auto all = Range::buffer(1,0,1024);
    queue.import({all,4,Stage::compute,Access::storageWrite});
    rejected([&]{queue.import(upload(all,5));});
    const auto read = queue.step(1,{{all,4,Stage::indirect,Access::indirect}});
    oneEdge(read,Hazard::RAW,all,{0,0,4,Stage::compute,Access::storageWrite},
            {1,1,4,Stage::indirect,Access::indirect});
    const auto second = queue.step(2,{uniform(all,4)});
    oneEdge(second,Hazard::RAW,all,{0,0,4,Stage::compute,Access::storageWrite},
            {2,2,4,Stage::fragment,Access::uniform});
    for (std::uint64_t i=3; i<=1000; ++i)
        check(queue.step(i,{uniform(all,4)}).edges.empty(),"redundant same-class visibility barrier");
    const auto overwrite = queue.step(1001,{upload(all,5)});
    check(overwrite.edges.size()==3 && overwrite.transitions.empty(),"unbounded history or missed reader");
    check(overwrite.edges[0].hazard==Hazard::WAW && overwrite.edges[0].before.submission==0 &&
          overwrite.edges[1].hazard==Hazard::WAR && overwrite.edges[1].before.pass==1 &&
          overwrite.edges[2].hazard==Hazard::WAR && overwrite.edges[2].before.pass==1000,
          "read chain lost an access class");
    const auto blind = queue.step(1002,{upload(all,6)});
    oneEdge(blind,Hazard::WAW,all,{1001,1001,5,Stage::transfer,Access::transferWrite},
            {1002,1002,6,Stage::transfer,Access::transferWrite});
}

void byteRanges()
{
    Planner queue;
    queue.buffer(7,128);
    const auto left = Range::buffer(7,0,64);
    const auto right = Range::buffer(7,64,64);
    const auto whole = Range::buffer(7,0,128);
    const auto partial = Range::buffer(7,48,32);
    queue.import(upload(left,1));
    rejected([&]{queue.step(1,{copy(whole,1)});}); // uninitialized suffix
    rejected([&]{queue.import(upload(whole,1));});
    const auto separated = queue.step(1,{uniform(left,1),upload(right,1)});
    oneEdge(separated,Hazard::RAW,left,{0,0,1,Stage::transfer,Access::transferWrite},
            {1,1,1,Stage::fragment,Access::uniform});
    const auto write = queue.step(2,{upload(partial,2)});
    check(write.edges.size()==3,"partial update dependencies");
    check(write.edges[0].range==Range::buffer(7,48,16) && write.edges[0].hazard==Hazard::WAW &&
          write.edges[1].range==Range::buffer(7,48,16) && write.edges[1].hazard==Hazard::WAR &&
          write.edges[2].range==Range::buffer(7,64,16) && write.edges[2].hazard==Hazard::WAW,
          "overly broad or missing overlap");
    rejected([&]{queue.step(3,{copy(whole,1)});});
    rejected([&]{queue.step(3,{copy(whole,2)});});
    rejected([&]{queue.step(3,{upload(whole,2)});}); // rejected after staging the prefix
    const auto read = queue.step(3,{copy(Range::buffer(7,0,48),1),copy(partial,2),
                                    copy(Range::buffer(7,80,48),1)});
    check(read.edges.size()==3 && read.edges[1].range==partial &&
          read.edges[1].before.pass==2 && read.edges[1].after.pass==3,"fragmented mixed-version read");
    queue.step(4,{upload(whole,3)});
    check(queue.step(5,{uniform(whole,3)}).edges.size()==1,"full byte overwrite did not coalesce");
}

void subresources()
{
    Planner queue;
    queue.image(8,6,4);
    const auto all = Range::image(8,0,6,0,4);
    const auto middle = Range::image(8,1,4,1,2);
    queue.import({all,5,Stage::depthTests,Access::depthWrite});
    auto depth = queue.step(1,{sample(middle,5)});
    oneTransition(depth,middle,Layout::depth,Layout::shaderRead);
    const auto tile = Range::image(8,2,1,1,1);
    auto copyOut = queue.step(2,{copy(tile,5)});
    oneTransition(copyOut,tile,Layout::shaderRead,Layout::transferSrc);
    check(copyOut.edges.size()==2 && copyOut.edges[0].hazard==Hazard::RAR &&
          copyOut.edges[0].before.access==Access::sample && copyOut.edges[1].hazard==Hazard::RAW,
          "read-to-read transition dependencies");
    auto vertex = queue.step(2,{{tile,5,Stage::vertex,Access::sample}});
    oneTransition(vertex,tile,Layout::transferSrc,Layout::shaderRead);
    const auto again = queue.step(3,{sample(tile,5)});
    check(again.edges.size()==1 && again.edges[0].hazard==Hazard::RAW && again.transitions.empty(),
          "visibility from an earlier layout leaked into a later one");
    const auto untouched = Range::image(8,2,1,0,1);
    const auto differentLayer = Range::image(8,5,1,1,1);
    auto disjoint = queue.step(3,{sample(untouched,5),upload(differentLayer,6)});
    check(disjoint.edges.size()==2 && disjoint.transitions.size()==2 &&
          disjoint.transitions[0].before==Layout::depth && disjoint.transitions[1].before==Layout::depth,
          "distinct mip and layer retained wrong layout");
    const auto replace = queue.step(4,{{tile,6,Stage::compute,Access::storageWrite}});
    oneTransition(replace,tile,Layout::shaderRead,Layout::general);
    check(replace.edges.size()==3 && replace.edges[1].hazard==Hazard::WAR &&
          replace.edges[2].hazard==Hazard::WAR,"lost shader stage before image store");
    rejected([&]{queue.step(5,{sample(all,5)});});
    queue.step(5,{upload(all,7)});
    const auto united = queue.step(6,{sample(all,7)});
    check(united.edges.size()==1,"image did not coalesce");
    oneTransition(united,all,Layout::transferDst,Layout::shaderRead);
}

void validation()
{
    Planner queue;
    rejected([&]{queue.image(0);});
    rejected([&]{queue.buffer(1,0);});
    rejected([&]{queue.image(1,2,0);});
    queue.buffer(1,UINT64_MAX);
    queue.image(2,5,2);
    rejected([&]{queue.image(1);});
    const auto b = Range::buffer(1,0,32);
    const auto i = Range::image(2);
    rejected([&]{queue.step(0,{upload(b,1)});});
    rejected([&]{queue.step(1,{upload(b,0)});});
    rejected([&]{queue.step(1,{upload(Range::buffer(1,UINT64_MAX-8,16),1)});});
    rejected([&]{queue.step(1,{upload(Range::buffer(1,0,0),1)});});
    rejected([&]{queue.step(1,{upload(Range::image(2,4,2),1)});});
    rejected([&]{queue.step(1,{upload(Range::image(2,1,1,1,UINT32_MAX),1)});});
    rejected([&]{queue.step(1,{upload(Range::image(2,1,1,0,0),1)});});
    rejected([&]{queue.step(1,{upload(Range::image(1),1)});});
    rejected([&]{queue.step(1,{upload(Range::image(3),1)});});
    rejected([&]{queue.step(1,{{i,1,Stage::compute,Access::colorWrite}});});
    rejected([&]{queue.step(1,{{b,1,Stage::fragment,Access::transferWrite}});});
    rejected([&]{queue.import(sample(i,1));});
    queue.step(1,{upload(b,1),upload(i,1)});
    rejected([&]{queue.step(2,{sample(b,1)});});
    rejected([&]{queue.step(2,{uniform(i,1)});});
    rejected([&]{queue.step(2,{{i,1,Stage::transfer,Access::sample}});});
    rejected([&]{queue.step(2,{sample(i,1),copy(i,1)});});
    rejected([&]{queue.step(2,{upload(b,2),copy(b,2)});});
    rejected([&]{queue.step(2,{copy(b,1),upload(Range::buffer(1,16,32),2)});});
    rejected([&]{queue.step(2,{upload(i,2),upload(i,3)});});
    rejected([&]{queue.step(9,{upload(b,2),sample(i,2)});});
    const auto valid = queue.step(2,{uniform(b,1),sample(i,1),{b,1,Stage::vertexInput,Access::index}});
    check(valid.edges.size()==3 && valid.edges.front().after.pass==2,"failed pass mutated state");
    rejected([&]{queue.retire(1,1);});
    queue.retire(1,2);
    rejected([&]{queue.step(3,{copy(b,1)});});
    rejected([&]{queue.retire(1,2);});
    queue.step(3,{upload(i,2)});
    rejected([&]{queue.retire(2,2);});
    queue.retire(2,3);
}

void denseReference()
{
    // Independent per-subresource model. Every written cell must get exactly
    // one WAW dependency, from its own writer, with no outside cells included.
    Planner queue;
    constexpr std::uint32_t layers = 7, levels = 5;
    queue.image(8,layers,levels);
    queue.import(upload(Range::image(8,0,layers,0,levels),1));
    std::uint64_t version[layers][levels]{};
    for (auto& row : version)
        for (auto& cell : row) cell = 1;
    std::mt19937 random(81788);
    for (std::uint64_t frame=2; frame<=513; ++frame)
    {
        const auto x = static_cast<std::uint32_t>(random()%layers);
        const auto y = static_cast<std::uint32_t>(random()%levels);
        const auto w = 1u+static_cast<std::uint32_t>(random()%(layers-x));
        const auto h = 1u+static_cast<std::uint32_t>(random()%(levels-y));
        const auto step = queue.step(frame,{upload(Range::image(8,x,w,y,h),frame)});
        check(step.transitions.empty(),"identical layouts changed");
        bool seen[layers][levels]{};
        for (const auto& edge : step.edges)
        {
            const auto& r = edge.range;
            check(edge.hazard==Hazard::WAW && edge.after.version==frame && r.id==8 &&
                  r.offset+r.size<=layers && r.mip+r.mips<=levels,"invalid rectangle dependency");
            for (auto i=r.offset; i<r.offset+r.size; ++i)
                for (auto j=r.mip; j<r.mip+r.mips; ++j)
                {
                    check(!seen[i][j] && version[i][j]==edge.before.version,"wrong rectangle writer");
                    seen[i][j] = true;
                }
        }
        for (std::uint32_t i=0; i<layers; ++i)
            for (std::uint32_t j=0; j<levels; ++j)
            {
                const bool changed = i>=x && i<x+w && j>=y && j<y+h;
                check(seen[i][j]==changed,"lost or spurious rectangle coverage");
                if (changed) version[i][j] = frame;
            }
    }
}

void logicalPlan()
{
    using render::Pass;
    using render::Write;
    using Input = render::Access;
    const std::array passes{
        Pass{"read",{{"b",Input::copyTexture}},{}},
        Pass{"unrelated",{},{{"aux",Write::color}}},
        Pass{"light",{{"z",Input::sample}},{{"b",Write::color}}},
        Pass{"raster",{{"mesh",Input::vertex}},{{"a",Write::color},{"z",Write::depth}}}
    };
    const auto order = render::compile(passes,std::array{render::Version{"mesh",Write::buffer}},
                                      std::array{std::string{"read"}});
    Planner queue;
    const auto mesh = Range::buffer(9,0,16);
    const auto target = Range::image(1);
    const auto depth = Range::image(2);
    queue.buffer(9,16);
    queue.import(upload(mesh,1));
    queue.image(1);
    queue.image(2);
    std::array<std::vector<Use>,4> uses;
    uses[0] = {copy(target,2)};
    uses[2] = {sample(depth,1),{target,2,Stage::colorOutput,Access::colorWrite}};
    uses[3] = {{mesh,1,Stage::vertexInput,Access::vertex},{target,1,Stage::colorOutput,Access::colorWrite},
               {depth,1,Stage::depthTests,Access::depthWrite}};
    auto wrong = uses;
    wrong[0] = {copy(depth,1)}; // valid resource, wrong logical producer
    rejected([&]{queue.plan(1,order,wrong);});
    wrong[0] = {sample(target,2)};
    rejected([&]{queue.plan(1,order,wrong);});
    const auto steps = queue.plan(1,order,uses);
    check(steps.size()==3 && steps[0].edges[0].before.submission==0,"logical pruning or import");
    check(steps[1].edges.size()==2 && steps[1].edges[0].range==depth &&
          steps[1].edges[1].hazard==Hazard::WAW,"aliased logical version");
    check(steps[2].edges[0].before.pass==2 && steps[2].edges[0].after.pass==3,"logical ordering");

    const std::array aliasPasses{
        Pass{"update",{},{{"new",Write::storageBuffer}}},
        Pass{"readOld",{{"mesh",Input::vertex}},{},{"update"}}
    };
    const auto aliasOrder = render::compile(aliasPasses,std::array{render::Version{"mesh",Write::buffer}},
                                           std::array{std::string{"readOld"}});
    const std::array aliases{
        std::vector<Use>{{mesh,2,Stage::compute,Access::storageWrite}},
        std::vector<Use>{{mesh,2,Stage::vertexInput,Access::vertex}}
    };
    rejected([&]{queue.plan(2,aliasOrder,aliases);});
}
} // namespace

int main()
{
    lighting();
    importsAndReadChains();
    byteRanges();
    subresources();
    validation();
    denseReference();
    logicalPlan();
    std::cout << "PASS physical hazards, imports, versioning, subresources and logical pass bindings\n";
}
