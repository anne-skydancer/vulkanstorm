// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../../indra/newview/render_extract/scene.h"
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
        if (encode(s, 1) != reference) return 5;
        reject([&]{ encode(s, 0); });
        reject([&]{ encode(s, 9); });
        s.objects.push_back(rig);
        reject([&]{ encode(s, 2); });
        s.objects.pop_back();
        s.views[0].eye[0] = std::numeric_limits<float>::quiet_NaN();
        reject([&]{ encode(s, 1); });
    }
    reject([&]{ ids.touch(201, 5); });
}
