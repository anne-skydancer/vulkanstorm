// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "avatar_gpu.h"
#include "avatar_probe.h"
#include "../llvoavatarself.h"
#include "../llownshadowbudget.h"
#include "llavatarjoint.h"
#include <ostream>

// Private to llprojectorshadows.cpp. No viewer pointers survive a display for
// dereferencing. The only history is the anonymous key of a tile's last draw.
namespace render_extract
{
struct AvatarSession
{
    struct Stamp
    {
        unsigned frame = 0, count = 0;
        bool self = false;
        LLVector3 pelvis;
    };
    struct Test
    {
        const LLDrawable* drawable = nullptr;
        unsigned lamp = 0, face = 0, size = 0, age = 0;
        unsigned previous = 0, current = 0;
        bool point = false, consumed = false, measured = false;
        const char* cause = "";
        float distance = 0, moved = -1;
    };
    AvatarGpu gpu;
    std::map<unsigned, Stamp> history;
    std::array<Test, AvatarGpu::lamps> tests{};
    std::array<LLVector3, 3> joints;
    unsigned display = 0, frame = 0, due = 0, ran = 0, skipped = 0, waiting = 0;
    float elapsed = 0;
    int count = 0;
    GLuint live = 0, fixed = 0;
    bool enabled = false, replay = false, reading = false, heading = false;

    void release()
    {
        enabled = reading = replay = false;
        gpu.release();
        history.clear();
    }

    void start(unsigned now)
    {
        count = 0;
        frame = now;
        reading = replay = enabled = false;
        if (!avatarTrace(display) || gGLManager.mGLVersion < 4.59f || !isAgentAvatarValid()) return;
        const char* names[] = {"mChest", "mPelvis", "mKneeLeft"};
        for (int i = 0; i < 3; ++i)
        {
            auto* joint = gAgentAvatarp->getJoint(names[i]);
            if (!joint) return;
            joints[i] = joint->getWorldPosition();
        }
        if (history.size() > 32768) history.clear();
        enabled = true;
    }

    void lights(int w, int h, const float* view, GLuint texture)
    {
        unsigned id = 0;
        if (!enabled || frame != LLFrameTimer::getFrameCount() || !avatarTrace(id) || id != display ||
            !count || !texture) return;
        AvatarGpu::Points points{};
        for (int i = 0; i < 3; ++i)
        {
            const auto eye = glm::make_mat4(view) * glm::vec4(glm::make_vec3(joints[i].mV), 1.f);
            const auto clip = get_current_projection() * eye;
            if (!(clip.w > 0 && std::abs(clip.x) < clip.w && std::abs(clip.y) < clip.w)) return;
            points[i] = {int((.5f + .5f*clip.x/clip.w)*float(w)), int((.5f + .5f*clip.y/clip.w)*float(h))};
        }
        points[3] = {points[0].x + (points[0].x > w/2 ? -h/4 : h/4), points[0].y};
        reading = gpu.prepare(w, h, points);
        if (reading) gpu.queue(texture, AvatarGpu::pre);
    }

    void finish(GLuint texture)
    {
        unsigned id = 0;
        auto* file = avatarTrace(id);
        if (!enabled || !file || id != display || frame != LLFrameTimer::getFrameCount()) return;
        if (reading)
        {
            gpu.queue(texture, AvatarGpu::post);
            gpu.collect();
        }
        if (!heading)
        {
            *file << "display,frame,due,ran,ms,cap_skips,static_wait,ready,lamp,point,face,size,age,cause,"
                     "previous,current,move_m,range_m,consumed,measured";
            for (auto channel : {"pre","post","live","fresh","static"})
                for (auto site : {"chest","pelvis","knee","control"}) *file << ',' << channel << '_' << site;
            *file << '\n';
            heading = true;
        }
        for (int i = 0; i < std::max(count, 1); ++i)
        {
            const Test& t = count ? tests[i] : Test{};
            *file << id << ',' << frame << ',' << due << ',' << ran << ',' << elapsed << ',' << skipped
                  << ',' << waiting << ',' << reading << ',' << t.lamp << ',' << t.point << ',' << t.face
                  << ',' << t.size << ',' << t.age << ',' << t.cause << ',' << t.previous << ',' << t.current
                  << ',' << t.moved << ',' << t.distance << ',' << t.consumed << ',' << t.measured;
            for (int slot : {AvatarGpu::pre, AvatarGpu::post, 3*i, 3*i+1, 3*i+2})
                for (int p = 0; p < AvatarGpu::patches; ++p)
                {
                    *file << ',';
                    if (slot >= AvatarGpu::pre ? reading : t.measured) *file << gpu.mean(slot, p);
                }
            *file << '\n';
        }
        if (!(id % 32)) file->flush();
        reading = enabled = false;
    }
};
}
