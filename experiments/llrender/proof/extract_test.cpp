// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/newview/render_extract/scene.h"
#include "../../../indra/newview/render_extract/tilt.h"
#include <fstream>
#include <string>

using namespace render_extract;

template<class F> void reject(F f)
{
    try { f(); }
    catch (const std::exception&) { return; }
    throw std::runtime_error("invalid packet accepted");
}

int main()
{
    Ids<int> ids;
    for (Word tick=1; tick<=10; ++tick)
    {
        Sample s;
        s.tick = tick;
        s.world = 1;
        s.width = 1200;
        s.height = 800;
        s.origin = {1000000000., 0., 0.};
        if (tick >= 8) s.origin[0] += 256.;
        s.views.resize(2);
        s.views[0].eye[1] = static_cast<float>(tick);
        s.views[1].camera = 3;
        s.views[1].mask = {1, 2, 4};
        s.ui = {{0, 0, 0, 100, 100}, {1, 0, 0, 20, 200}};
        Object rig, caster, light;
        rig.key = ids.touch(201, tick);
        rig.flags = Avatar | Enabled;
        rig.pose.push_back({1, -1, {}});
        if (tick >= 4) rig.pose.front().local.position[0] = 0.5f;
        s.objects.push_back(rig);
        if (tick != 6)
        {
            caster.key = ids.touch(202, tick);
            caster.skeleton = rig.key;
            caster.flags = Enabled | Rigged | Attached;
            caster.visibleStamp = tick == 1;
            caster.low = {tick < 3 ? 5.f : 9.f, -1.f, -1.f};
            caster.high = {caster.low[0]+2.f, 1.f, 1.f};
            caster.trs.position[0] = caster.low[0]+1;
            Face f;
            f.family = 3;
            f.alpha = 2;
            f.cutoff = tick < 5 ? .5f : .25f;
            caster.faces.push_back(f);
            if (tick==9) caster.flags |= Hidden;
            if (tick==10) caster.flags |= BoundsUnknown;
            s.objects.push_back(caster);
        }
        light.key = ids.touch(203, tick);
        light.flags = Light | Eligible | Enabled;
        light.nearby = tick % 2;
        light.light.radius = tick < 5 ? 10.f : 12.f;
        s.objects.push_back(light);
        auto reference = encode(s, 1);
        std::reverse(s.objects.begin(), s.objects.end());
        for (auto jobs : {2, 4, 8})
            if (encode(s, jobs) != reference) return 2;
        std::ofstream out(std::to_string(tick)+".m1", std::ios::binary);
        out.write(reinterpret_cast<const char*>(reference.data()), static_cast<std::streamsize>(reference.size()));
        out.close();
        if (!out) return 3;
        std::reverse(s.ui.begin(), s.ui.end());
        if (encode(s, 1) == reference) return 4;
        std::reverse(s.ui.begin(), s.ui.end());
        s.origin[1] = -0.;
        s.objects.back().pose.front().local.position[2] = std::bit_cast<float>(0x80000000u);
        if (encode(s, 1) != reference) return 5;
        s.objects.back().pose.front().local.position[2] = std::bit_cast<float>(0x80000001u);
        if (encode(s, 1) == reference) return 6;
        s.objects.back().pose.front().local.position[2] = std::numeric_limits<float>::infinity();
        reject([&]{ encode(s, 1); });
        s.objects.back().pose.front().local.position[2] = 0;
        reject([&]{ encode(s, 0); });
        reject([&]{ encode(s, 9); });
        s.objects.push_back(rig);
        reject([&]{ encode(s, 2); });
        s.objects.pop_back();
        s.views[0].eye[0] = std::numeric_limits<float>::quiet_NaN();
        reject([&]{ encode(s, 1); });
    }
    reject([&]{ ids.touch(201, 5); });

    Encoder output;
    tiltHeader(output, 5);
    TiltFrame frame;
    LightLayouts submitted;
    std::ofstream layouts("layouts.bin", std::ios::binary);
    frame.at = {1, 0, 0};
    frame.steadyMs = 10;
    frame.doneMs = frame.steadyMs + 4;
    frame.route(false, true, false, false);
    frame.emit(output);
    submitted.flush(layouts, 1, frame);
    const Real3 light{0, 1, 0};
    const float splits[] = {.1f, 4.f, 8.f, 16.f, 32.f};
    const std::array<float, 16> identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    frame.at = {.6f, 0, -.8f};
    frame.steadyMs += 15;
    frame.doneMs += 15;
    frame.sample = 6;
    frame.route(true, true, false, false);
    frame.fit(1, light.data(), splits, identity.data(), identity.data(), false);
    frame.width = 800;
    frame.height = 600;
    frame.modelview = frame.eyeProjection = identity;
    frame.shadowDetail = 2;
    frame.localMode = 2;
    frame.selected[0] = 8;
    frame.target[0] = 9;
    frame.weight[0] = .25f;
    frame.emit(output);
    submitted.flush(layouts, 2, frame);
    frame.steadyMs += 15;
    frame.doneMs += 15;
    frame.origin[0] += 256;
    frame.eye[0] -= 256;
    frame.sample = 0;
    frame.route(true, true, true, true);
    auto shift = identity;
    shift[12] = 256;
    frame.fit(1, light.data(), splits, shift.data(), identity.data(), true);
    frame.modelview = shift;
    frame.localMode = 3;
    frame.shadowMethod = 2;
    frame.selected = frame.target = {};
    frame.weight = {};
    auto& spots = frame.routes[static_cast<size_t>(Path::SpotScreen)];
    spots.add(9, light.data(), 3.f, light.data());
    spots.add(8, light.data(), 3.f, light.data());
    frame.pointTiles.add(4, 5, 0, 0, 128, 1, 0);
    frame.spotTiles.add(3, 0, 0, 0, 1024, 1, 0);
    frame.spotTiles.add(3, 1, 1024, 0, 512, 1, 0);
    frame.emit(output);
    submitted.add(false, 3, 0, 1024, 1.65f, .05f, .05f);
    submitted.add(false, 3, 1, 512, 1.65f, .05f, .05f);
    submitted.add(true, 4, 5, 128, 0.f, 0.f, 0.f);
    submitted.flush(layouts, 3, frame);
    // Same view. First permute submissions and change only a tile's content,
    // then change lamp radius and relocate the tile without redrawing it.
    frame.steadyMs += 15;
    frame.doneMs += 15;
    spots = {};
    spots.add(8, light.data(), 3.f, light.data());
    spots.add(9, light.data(), 3.f, light.data());
    frame.pointTiles = {};
    frame.pointTiles.add(4, 5, 0, 0, 128, 1, 3);
    frame.spotTiles = {};
    frame.spotTiles.add(3, 1, 0, 0, 256, 1, 0);
    frame.spotTiles.add(3, 2, 1024, 0, 512, 1, 0);
    frame.emit(output);
    submitted.add(false, 3, 1, 256, 1.65f, .05f, .05f);
    submitted.add(false, 3, 2, 512, 1.65f, .05f, .05f);
    submitted.add(true, 4, 5, 128, 0.f, 0.f, 0.f);
    submitted.flush(layouts, 4, frame);
    frame.steadyMs += 15;
    frame.doneMs += 15;
    spots = {};
    spots.add(8, light.data(), 5.f, light.data());
    spots.add(9, light.data(), 3.f, light.data());
    frame.pointTiles = {};
    frame.pointTiles.add(4, 5, 128, 0, 128, 1, 3);
    frame.spotTiles = {};
    frame.emit(output);
    submitted.add(true, 4, 5, 128, 0.f, 0.f, 0.f);
    submitted.flush(layouts, 5, frame);
    layouts.close();
    if (!layouts) return 8;
    std::ofstream trace("angles.bin", std::ios::binary);
    trace.write(reinterpret_cast<const char*>(output.bytes.data()), static_cast<std::streamsize>(output.bytes.size()));
    trace.close();
    if (!trace) return 7;
}
