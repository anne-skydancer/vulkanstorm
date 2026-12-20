// SPDX-License-Identifier: GPL-3.0-or-later
#include "../core/alpha_stream.h"
#include <cassert>
#include <iostream>

using namespace render::alpha_stream;

int main()
{
    Recorder recorder;
    View view{12, 2560, 1369, 8, 77, 42};
    Texture base;
    base.asset = 84;
    base.name = 9;
    base.metadata = true;
    base.discard = 1;
    base.bindings.fill({0,9,Route::direct});
    Texture missing;
    missing.role = Map::normal;
    missing.bindings.fill({0,0,Route::unused});
    Draw d;
    d.state.vertices = 90;
    d.state.indices = 91;
    d.state.indexBytes = 2;
    d.count = 300;
    d.end = 199;
    d.firstIndex = 122;
    d.seed = 123;
    std::array<Draw, 6> draws{d, d, d, d, d, d};
    draws[1].firstIndex += 300;
    draws[1].seed = 456;
    draws[2].rank = 1;
    draws[3].state.family = Family::material;
    draws[3].state.gloss = .05f;
    draws[4].state.family = Family::pbr;
    draws[4].state.rigged = draws[5].state.rigged = true;
    draws[4].state.poseKnown = true;
    draws[4].state.poseFrame = 43;
    draws[5].state.glow = draws[5].state.animated = true;
    auto pass = [&](Stage stage)
    {
        for (const Draw& draw : draws)
        {
            std::array<Texture, 2> inputs{base, missing};
            recorder.record(stage, draw, 30 + Word(stage), inputs);
            inputs[0] = {}; // caller storage may disappear immediately
        }
    };

    recorder.begin(view);
    pass(Stage::total);
    pass(Stage::depth);
    pass(Stage::accumulation);
    Draw residual = d;
    residual.state.particle = true;
    recorder.record(Stage::residual, residual, 50, {&base, 1});
    residual.state.customBlend = true;
    recorder.record(Stage::residual, residual, 51, {&base, 1});
    assert(!recorder.latest(12));
    const auto stats = recorder.finish(true);
    const auto* frame = recorder.latest(12);
    assert(frame && stats.consistent && !recorder.latest(13));
    assert(frame->view.seedFrame == 77 && frame->view.samples == 8);
    assert(stats.commands == 6 && stats.runs == 5 && stats.triangles == 600);
    assert(stats.ready == 6 && stats.blocked == 0 && stats.fallback == 0);
    assert(stats.glare == 2 && stats.rigged == 2 && stats.animated == 1 && stats.glow == 1);
    assert(stats.missing == 6 && stats.unverified == 6 && stats.particles == 2 && stats.customBlend == 1);
    assert(stats.residualTriangles == 200 && frame->residual.size() == 2);
    assert(frame->residual[1].program[0] == 51 && frame->maps(frame->residual[1]).size() == 1);
    for (Word i = 0; i < draws.size(); ++i)
    {
        const auto& row = frame->draws[i];
        const auto& command = frame->plan.commands[i];
        assert(row.draw == draws[i] && frame->maps(row)[0] == base);
        assert(row.program[0] == 30 && row.program[1] == 31 && row.program[2] == 32);
        assert(command.baseInstance == i && command.firstIndex == draws[i].firstIndex);
        assert(command.count == 300 && command.baseVertex == 0 && command.instances == 1);
    }

    // Same-size mismatches must not publish. Exercise reordered commands,
    // material, animated UV, rigging, rank, seed, sampler and image churn.
    for (int fault = 0; fault < 13; ++fault)
    {
        recorder.begin(view);
        assert(!recorder.latest(12));
        pass(Stage::total);
        const auto saved = draws;
        const Texture original = base;
        switch (fault)
        {
        case 0: std::swap(draws[0], draws[1]); break;
        case 1: ++draws[3].state.revision; break;
        case 2: draws[5].state.uv[12] = .25f; break;
        case 3: draws[4].state.rigged = false; break;
        case 4: ++draws[1].rank; break;
        case 5: ++draws[0].seed; break;
        case 6: ++base.filter; break;
        case 7: ++base.name; break;
        case 8: ++base.discard; break;
        case 9: ++draws[4].state.poseFrame; break;
        case 10: base.metadata = false; break;
        case 11: ++draws[1].state.geometryRevision; break;
        }
        pass(Stage::depth);
        draws = saved;
        base = original;
        if (fault==12) ++draws[2].state.geometryRevision;
        pass(Stage::accumulation);
        draws = saved;
        assert(!recorder.finish(true).consistent && !recorder.latest(12));
    }

    recorder.begin(view);
    pass(Stage::total);
    pass(Stage::accumulation);
    assert(!recorder.finish(true).consistent); // missing stage
    recorder.begin(view);
    pass(Stage::depth);
    pass(Stage::total);
    assert(!recorder.finish(true).consistent); // reversed order
    recorder.begin(view);
    recorder.record(Stage::total, residual, 50, {&base, 1});
    assert(!recorder.finish(true).consistent); // residual leaked into the plan
    recorder.begin(view);
    recorder.record(Stage::residual, d, 50, {&base, 1});
    assert(!recorder.finish(true).consistent); // ordinary leaked into residual
    recorder.begin(view);
    assert(!recorder.finish(false).consistent && !recorder.latest(12));
    recorder.begin({});
    assert(!recorder.finish(true).consistent);
    view.display++;
    view.width = 1920;
    recorder.begin(view);
    recorder.record(Stage::residual, residual, 50, {&base, 1});
    assert(recorder.finish(true).consistent);
    assert(recorder.latest(13)->plan.commands.empty() && recorder.latest(13)->view.width == 1920);
    recorder.cancel();
    assert(!recorder.latest(13));
    std::cout << "ordered alpha: immutable three-pass plan, residual and rejection cases passed\n";
}
