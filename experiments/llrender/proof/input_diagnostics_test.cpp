// SPDX-License-Identifier: GPL-3.0-or-later
#include "../adapters/input_diagnostics.h"
#include <iostream>

namespace d=render::input_diagnostics;
namespace l=render::light_work;
namespace a=render::alpha_stream;
using render::scene::require;
using d::LampIssue;
using d::Missing;

void lights()
{
    l::Projection p;
    p.farDepth=12;
    const auto mask=[&](bool spot,double x,double y,l::Mask expected)
    {
        auto q=p;
        q.tanX=x;
        q.tanY=y;
        const auto result=l::inspectLayout(spot,q);
        require(result.issue==l::ProjectionIssue::valid && result.faces==expected &&
                l::layout(spot,q)==expected);
    };
    mask(false,1,1,63);
    mask(true,1.05,1,1);
    mask(true,1.05001,1,7);
    mask(true,1,1.05001,25);
    mask(true,1.01,1.05001,31);

    d::Lamps frame,total;
    const auto reject=[&](const l::Projection& q,LampIssue expected)
    {
        const auto result=l::inspectLayout(true,q);
        const auto issue=d::projectionIssue(result.issue);
        require(!result.faces && issue==expected);
        bool rejected=false;
        try { l::layout(true,q); }
        catch (const std::invalid_argument&) { rejected=true; }
        require(rejected);
        frame.observe(issue,true);
    };
    const auto inf=std::numeric_limits<double>::infinity();
    auto q=p;
    q.apex[2]=inf;
    reject(q,LampIssue::apex);
    q=p; q.up[0]=inf;
    reject(q,LampIssue::axes);
    q=p; q.farDepth=inf;
    reject(q,LampIssue::scalars);
    q=p; q.farDepth=q.nearDepth;
    reject(q,LampIssue::depth);
    q=p; q.tanX=0;
    reject(q,LampIssue::slope);
    q=p; q.margin=-1;
    reject(q,LampIssue::margin);
    q=p; q.up[1]=1.01;
    reject(q,LampIssue::length);
    q=p; q.up=q.right;
    reject(q,LampIssue::orthogonality);

    const render::scene::Vec3 unit={1,1,1};
    const auto bad=std::numeric_limits<float>::quiet_NaN();
    require(d::projectorIssue(unit,unit)==LampIssue::valid);
    require(d::projectorIssue({1,bad,0},unit)==LampIssue::parameters);
    require(d::projectorIssue({0,0,0},unit)==LampIssue::angle);
    require(d::projectorIssue({3.1f,0,0},unit)==LampIssue::angle);
    require(d::projectorIssue(unit,{0,1,1})==LampIssue::scale);
    require(d::projectorIssue(unit,{1,bad,1})==LampIssue::scale);
    frame.observe(LampIssue::object,false);
    frame.observe(LampIssue::path,false);
    frame.observe(LampIssue::valid,true);
    total.publish(frame);
    frame={};
    frame.observe(LampIssue::valid,false);
    total.publish(frame);
    require(total.frames==2 && total.affected==1 && total.rejected==10 &&
            total.rejectedSpots==8 && total.rejectedPoints==1);
    require(total.byIssue[unsigned(LampIssue::path)]==1 && total.byIssue[unsigned(LampIssue::valid)]==2);
}

void textures()
{
    using a::Map;
    a::State s;
    s.family=a::Family::material;
    // The accumulation pass can use either material map even when neither
    // of the two alpha-only passes would need its glare contribution.
    d::Textures masks;
    for (unsigned i=0;i<16;++i)
    {
        s.shaderMask=i;
        for (auto role:{Map::normal,Map::packed})
        {
            const bool enabled=(i&(role==Map::normal ? 8u : 4u))!=0;
            require(masks.classify(s,role,false,false,false,false)==(enabled ? Missing::required : Missing::unused));
        }
    }
    require(masks.disabled==16 && masks.absent==16 && masks.normal==8 && masks.packed==8);
    s.shaderMask=16;
    require(masks.classify(s,Map::normal,false,false,false,false)==Missing::uncertain);

    d::Textures total,frame;
    s.shaderMask=1;
    const auto disabled=frame.classify(s,Map::normal,false,false,false,false);
    frame.command(disabled);
    const auto hole=frame.classify(s,Map::base,true,false,false,false);
    frame.command(std::max(hole,frame.classify(s,Map::packed,true,false,false,false)));
    frame.command(frame.classify(s,Map::base,false,true,false,false));
    s.family=a::Family::pbr;
    frame.command(frame.classify(s,Map::normal,false,false,true,true));
    frame.command(std::max(frame.classify(s,Map::emissive,false,false,false,true),
                           frame.classify(s,Map::base,false,false,false,false)));
    frame.command(Missing::none);
    total.publish(frame);
    require(total.frames==1 && total.commands==6 && total.missing==5 &&
            total.unused==1 && total.uncertain==3 && total.required==1);
    require(total.absent==1 && total.unnamed==1 && total.base==1 && total.emissive==1 &&
            total.disabled==2 && total.indexed==1 && total.normalChoice==1 && total.unknown==1);

    // Check publication against the actual three-stage recorder. One
    // rejected sequence and the two verification stages add no duplicates.
    a::Recorder recorder;
    a::Draw draw;
    draw.state.vertices=7;
    draw.state.indices=8;
    draw.state.indexBytes=2;
    draw.count=3;
    draw.end=2;
    for (unsigned i=0;i<2;++i)
    {
        recorder.begin({i+1,640,480,8,2,4});
        frame={};
        a::Texture base;
        frame.command(frame.classify(draw.state,Map::base,false,false,false,false));
        recorder.record(a::Stage::total,draw,30,{&base,1});
        recorder.record(a::Stage::depth,draw,31,{&base,1});
        base.name=i;
        recorder.record(a::Stage::accumulation,draw,32,{&base,1});
        const auto stats=recorder.finish(true);
        require(stats.consistent==(i==0));
        if (stats.consistent)
        {
            require(stats.commands==frame.commands && stats.missing==frame.missing);
            total.publish(frame);
        }
    }
    require(total.frames==2 && total.commands==7 && total.missing==6 &&
            total.required==2 && total.uncertain==3 && total.unused==1);
    require(total.absent==2 && total.base==2);
}

int main()
{
    lights();
    textures();
    std::cout << "PASS M5 lamp and texture diagnostics\n";
}
