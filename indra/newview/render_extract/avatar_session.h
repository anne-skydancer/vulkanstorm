// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "avatar_gpu.h"
#include "whole_gpu.h"
#include "whole_avatar.h"
#include "avatar_probe.h"
#include "../llvoavatarself.h"
#include "../llownshadowbudget.h"
#include "llavatarjoint.h"
#include <ostream>

// Private to llprojectorshadows.cpp. No viewer pointers survive a display for
// dereferencing. The only history is the anonymous key of a tile's last draw.
namespace render_extract
{
struct AvatarDisplay
{
    struct Test
    {
        const LLDrawable* drawable = nullptr;
        unsigned lamp = 0, face = 0, size = 0, age = 0;
        unsigned previous = 0, current = 0;
        bool point = false, consumed = false, measured = false;
        const char* cause = "";
        float distance = 0, moved = -1;
    };
    std::array<Test, AvatarGpu::lamps> tests{};
    unsigned display = 0, frame = 0, due = 0, ran = 0, skipped = 0, waiting = 0, sites = 0;
    float elapsed = 0;
    int count = 0;
    bool reading = false;
    void write(std::ostream* file, const AvatarGpu& gpu, bool& heading) const;
};

struct AvatarSession : AvatarDisplay
{
    struct Stamp
    {
        unsigned frame = 0, count = 0;
        bool self = false;
        LLVector3 pelvis;
    };
    AvatarGpu gpu;
    WholeGpu full;
    WholeHeader header;
    std::set<const LLDrawable*> compareLamps;
    bool whole=false, collecting=false, complete=false;
    std::map<unsigned, Stamp> history;
    std::array<LLVector3, 3> joints;
    GLuint live = 0, fixed = 0;
    bool enabled = false, replay = false, heading = false;
    // Same main thread as the recorder. Drain before the stream closes or this
    // context releases its atlases. Do not retain LLDrawable pointers in flight.
    std::ostream* sink = nullptr;
    std::array<AvatarDisplay, AvatarGpu::slots> pending{};
    int front = 0, queued = 0;

    void drain(bool all)
    {
        while (queued)
        {
            const auto& row = pending[front];
            if (row.reading && !gpu.collect(front, all || queued == AvatarGpu::slots)) break;
            row.write(sink, gpu, heading);
            front = (front + 1) % AvatarGpu::slots;
            --queued;
        }
        if (!queued) sink = nullptr;
    }

    void release()
    {
        drain(true);
        full.release();
        wholeRelease();
        whole=collecting=complete=false;
        compareLamps.clear();
        enabled = reading = replay = false;
        gpu.release();
        history.clear();
    }

    void start(unsigned now)
    {
        count = 0;
        sites = 0;
        frame = now;
        reading = replay = enabled = false;
        whole=collecting=complete=false;
        if (wholeTrace(display) && gGLManager.mGLVersion>=4.59f)
        {
            whole=enabled=true;
            header={};
            header.display=display;
            header.frame=frame;
            compareLamps.clear();
            if (history.size()>32768) history.clear();
            return;
        }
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
        if (wholeTrace(id))
        {
            if (!whole || id!=display || frame!=LLFrameTimer::getFrameCount())
            {
                // Include geometry even with no admitted shadow work.
                whole=true;
                display=id;
                frame=LLFrameTimer::getFrameCount();
                header={};
                header.display=id;
                header.frame=frame;
                compareLamps.clear();
            }
            complete=false;
            collecting=wholeOpaqueDepth() && full.prepare(w,h,texture);
            if (!collecting || !isAgentAvatarValid()) return;
            // These *only* label an extra torso region. They cannot select
            // pixels or lamps, and absent joints never disable measurement.
            const auto v=glm::make_mat4(view);
            const auto vp=get_current_projection()*v;
            auto project=[&](const char* name, float& x, float& y)
            {
                auto* joint=gAgentAvatarp->getJoint(name);
                if (!joint) return false;
                auto pos=joint->getWorldPosition();
                const auto clip=vp*glm::vec4(glm::make_vec3(pos.mV),1.f);
                if (!(clip.w>0)) return false;
                x=(.5f+.5f*clip.x/clip.w)*float(w);
                y=(.5f+.5f*clip.y/clip.w)*float(h);
                return std::isfinite(x) && std::isfinite(y);
            };
            float lx=0,ly=0,rx=0,ry=0;
            if (project("mPelvis",header.lowX,header.lowY) && project("mNeck",header.highX,header.highY)
                && project("mShoulderLeft",lx,ly) && project("mShoulderRight",rx,ry))
                header.span=std::hypot(lx-rx,ly-ry);
            auto* pelvis=gAgentAvatarp->getJoint("mPelvis");
            if (pelvis)
            {
                auto forward=LLVector3::x_axis*pelvis->getWorldRotation();
                const auto pos=pelvis->getWorldPosition();
                const auto diff=glm::make_vec3(pos.mV)-glm::vec3(glm::inverse(v)[3]);
                if (glm::length(diff)>1.e-4f)
                    header.facing=glm::dot(glm::normalize(diff),glm::make_vec3(forward.mV));
            }
            return;
        }
        if (!enabled || frame != LLFrameTimer::getFrameCount() || !avatarTrace(id) || id != display ||
            !count || !texture) return;
        AvatarGpu::Points points{};
        int anchor = -1;
        for (int i = 0; i < 3; ++i)
        {
            const auto eye = glm::make_mat4(view) * glm::vec4(glm::make_vec3(joints[i].mV), 1.f);
            const auto clip = get_current_projection() * eye;
            if (!(clip.w > 0 && std::abs(clip.x) < clip.w && std::abs(clip.y) < clip.w)) continue;
            const int x = int((.5f + .5f*clip.x/clip.w)*float(w));
            const int y = int((.5f + .5f*clip.y/clip.w)*float(h));
            constexpr int margin = AvatarGpu::side / 2;
            if (x < margin || x >= w-margin || y < margin || y >= h-margin) continue;
            points[i] = {x, y};
            sites |= 1u << i;
            if (anchor < 0) anchor = i;
        }
        if (anchor < 0) return;
        // Keep the strip layout fixed. Never emit a value for an absent site.
        for (int i = 0; i < 3; ++i)
            if (!(sites & (1u << i))) points[i] = points[anchor];
        const auto p = points[anchor];
        const int offset = std::min(h/4, w/4);
        points[3] = {p.x + (p.x > w/2 ? -offset : offset), p.y};
        reading = gpu.prepare(w, h, points);
        if (reading)
        {
            sites |= 8u;
            gpu.queue(texture, AvatarGpu::pre);
        }
        else sites = 0;
    }

    void finish(GLuint texture)
    {
        unsigned id = 0;
        if (whole && collecting && wholeTrace(id) && display==id)
        {
            full.post(texture);
            collecting=false;
            complete=true;
            return;
        }
        auto* file = avatarTrace(id);
        if (!enabled || !file || id != display || frame != LLFrameTimer::getFrameCount()) return;
        drain(false);
        const int slot = (front + queued) % AvatarGpu::slots;
        if (reading)
        {
            gpu.queue(texture, AvatarGpu::post);
            gpu.submit(slot);
        }
        sink = file;
        pending[slot] = *this;
        for (auto& t : pending[slot].tests) t.drawable = nullptr;
        ++queued;
        reading = enabled = false;
    }
};

inline void AvatarDisplay::write(std::ostream* file, const AvatarGpu& gpu, bool& heading) const
{
    const unsigned id = display;
    if (!heading)
    {
        *file << "display,frame,due,ran,ms,cap_skips,static_wait,ready,lamp,point,face,size,age,cause,"
                 "previous,current,move_m,range_m,consumed,measured";
        for (auto channel : {"pre","post","live","fresh","static"})
            for (auto site : {"chest","pelvis","knee","control"}) *file << ',' << channel << '_' << site;
        *file << ",sites\n";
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
                if ((sites & (1u << p)) && (slot >= AvatarGpu::pre ? reading : t.measured))
                    *file << gpu.mean(slot, p);
            }
        *file << ',' << sites << '\n';
    }
    if (!(id % 32)) file->flush();
}
}
