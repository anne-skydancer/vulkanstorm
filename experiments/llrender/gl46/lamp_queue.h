// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "mixed_queue.h"

namespace render::gl46
{
// This executor serves a pair of views with the same ordered shadowed
// light list. Each packet consumes all its fixed and moving slots for both
// eyes before the next packet can overwrite any of them. No intermediate
// presentation, fence wait, state query or inter-context handoff.
inline MixedQueue::Count MixedQueue::executePackets(
    Work& work,const world::ProxyBuffer& reduced,std::span<const scene::Vec3> pts,
    std::span<const unsigned> ix,const Joints& pose,Programs p,Handle add,Handle lut,
    Options options,unsigned width,DrawTimers timers)
{
    using Words=std::array<unsigned,4>;
    struct Entry { Beam lamp; Words route; };
    struct Block { Words control; Entry entries[packetWidth]; };
    struct Batch { Index first,count; std::size_t offset; Handle cookie; };
    static_assert(sizeof(Entry)==448 && sizeof(Block)==3600);
    auto& family=work.family;
    auto& plan=family.lights;
    require(pool && width && width<=packetWidth && family.source && plan.frame &&
            family.source->frame==plan.frame && work.materials.size()==plan.frame->draws.size() &&
            family.source->bindings.size()==work.materials.size() && family.views.size()==views &&
            plan.views.size()==views && sizeof(Block)<=unsigned(d.maxBlock));
    const auto r=family.source->use;
    require(r.epoch==d.identity() && r.serial==d.nextReceipt().serial);
    const Index n=scene::index(plan.fixed.size());
    require(plan.moving.size()==n && plan.demands.size()==(n?1u:0u));
    const auto policy=n?plan.demands.begin()->first:1;
    const auto& sceneData=plan.frame->scene;
    std::vector<Handle> cookies(n);
    for (unsigned eyeId=0;eyeId<views;++eyeId)
    {
        const auto& v=family.views[eyeId];
        const auto& bindings=plan.views[eyeId].ordered;
        require(v.source && v.source->frame==plan.frame && v.source->use.epoch==r.epoch &&
                v.source->use.serial==r.serial && v.source->bindings.size()==work.materials.size() &&
                v.pending.empty() && v.beforeWater.draws.empty() && v.transmission.draws.empty() &&
                bindings.size()==n);
        for (Index j=0;j<n;++j)
        {
            const auto& f=plan.fixed[j];
            const auto& b=bindings[j];
            require(b.fixed==j && b.moving==j && plan.moving[j].fixed==j && b.light==f.light &&
                    f.policy==policy && f.demand.moving==f.demand.faces);
            const auto& lamp=sceneData.objects.at(b.light).lamp;
            require(lamp.has_value());
            if (lamp->projector)
            {
                const auto map=family.cookies.find(b.light);
                require(map!=family.cookies.end());
                cookies[j]=map->second.image;
                d.get(cookies[j],Type::texture);
            }
        }
    }
    const bool direct=mode==Mode::independent;
    const bool hasPose=!plan.compositeParts.empty();
    auto moving=world::compileMoving(family,std::span(&reduced,hasPose?1:0));
    require(moving && moving->size()==n);
    for (Index j=0;j<n;++j)
    {
        auto& job=moving->at(j);
        require(job.ordinary.empty() && (!hasPose || job.buffer==0));
        if (direct && hasPose)
        {
            const auto& light=plan.fixed[j];
            job.proxies.clear();
            for (Index k=0;k<reduced.parts.size();++k) if (reduced.parts[k].range.count)
            {
                const auto o=plan.compositeParts.at(k);
                if (o!=light.light && !std::binary_search(light.excluded.begin(),light.excluded.end(),o))
                    job.proxies.push_back({k,light.demand.faces});
            }
        }
    }
    Count stats;
    Uniforms u;
    std::vector<lamps::Job> jobs;
    std::vector<Mask> done(n);
    std::vector<Batch> batches;
    std::vector<bool> used(slots.size());
    std::vector<lamps::Demand> prior;
    bool pending=false,updated=false;
    start();
    try
    {
        u=pack(work,pose,options);
        if (direct)
        {
            jobs.reserve(n);
            for (Index i=0;i<n;++i)
            {
                const auto& a=plan.fixed[i].demand;
                jobs.push_back({{a,a.faces},i%unsigned(slots.size())});
            }
        }
        else
        {
            if (n) prior=plan.demands.at(policy);
            history.update(family);
            updated=true;
            std::vector<lamps::Demand> ordered;
            ordered.reserve(n);
            for (const auto& f:plan.fixed) ordered.push_back(f.demand);
            jobs=pool->begin(r.serial,r.epoch,policy,ordered);
            pending=true;
        }
        Index first=0;
        do
        {
            Block block{};
            Handle cookie{};
            Index count=0;
            while (count<width && first+count<n)
            {
                const Index j=first+count;
                const auto& job=jobs[j];
                if (cookies[j].id && cookie.id && cookies[j]!=cookie) break;
                bool collision=false;
                for (Index k=first;k<j;++k) collision|=jobs[k].slot==job.slot;
                if (collision) break;
                if (cookies[j].id) cookie=cookies[j];
                if (used[job.slot]) ++stats.aliases;
                used[job.slot]=true;
                block.entries[count]={u.beams[j],{job.slot,count,0,0}};
                auto write=job.group.redraw;
                for (const auto& part:moving->at(j).proxies) write|=part.faces;
                for (unsigned k=0;k<6;++k) if (write&(1u<<k))
                    u.face[j][k]=d.ring->push(&u.beams[j].faces[k],sizeof(Rows));
                ++count;
            }
            block.control={count,unsigned(!first),0,0};
            batches.push_back({first,count,d.ring->push(&block,sizeof(block)),cookie});
            first+=count;
        } while (first<n);
    }
    catch (...)
    {
        d.ring->abort();
        if (pending) pool->abort();
        if (updated)
        {
            history.reset();
            if (n)
            {
                for (Index j=0;j<n;++j) plan.fixed[j].demand=prior[j];
                plan.demands.at(policy).swap(prior);
            }
        }
        throw;
    }
    try
    {
        d.ring->publish();
        if (timers.start) gl.QueryCounter(timers.start,GL_TIMESTAMP);
        if (hasPose)
        {
            proxy.upload(reduced,pts,ix);
            ++stats.poseUploads;
        }
        for (unsigned i=0;i<views;++i)
        {
            geometry(work,i,u,p,stats);
            gl.ClearNamedFramebufferfv(targets[i].sum,GL_COLOR,0,zero);
            gl.ClearNamedFramebufferfv(targets[i].sum,GL_COLOR,1,zero);
        }
        for (unsigned pass=0;pass<(direct?views:1);++pass)
        for (const auto& batch:batches)
        {
            bool fixedState=false;
            for (Index k=0;k<batch.count;++k)
            {
                const Index j=batch.first+k;
                const auto mask=jobs[j].group.redraw;
                if (mask)
                {
                    if (!fixedState) baseline(pitch,pitch);
                    fixedState=true;
                    fixed(work,p.fixed,u,j,mask,stats,jobs[j].slot);
                }
                done[j]=mask;
            }
            if (hasPose) proxy.beginBatch();
            for (Index k=0;k<batch.count;++k)
            {
                const Index j=batch.first+k;
                auto& job=moving->at(j);
                Mask mask=0;
                for (const auto& part:job.proxies) mask|=part.faces;
                stats.movingFaces+=std::popcount(mask);
                ++stats.movingLamps;
                if (hasPose) proxy.draw(k,plan.fixed[j],job,reduced,d.ring->buffer(),u.face[j]);
                else proxy.empty(k,plan.fixed[j].demand.faces);
            }
            ++stats.packets;
            baseline(w,h);
            bind(15,batch.offset,sizeof(Block));
            gl.BindTextureUnit(4,slots.front().image);
            gl.BindTextureUnit(6,name(lut,Type::texture));
            gl.BindTextureUnit(8,batch.cookie.id?name(batch.cookie,Type::texture):name(lut,Type::texture));
            gl.BindTextureUnit(9,proxy.texture(0));
            for (unsigned i=pass;i<(direct?pass+1:views);++i)
            {
                const auto& t=targets[i];
                bind(7,u.view[i],sizeof(View));
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
                glDisable(GL_BLEND);
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,t.light);
                for (int j=0;j<4;++j) gl.BindTextureUnit(j,t.g[j]);
                gl.BindTextureUnit(11,t.depth);
                gl.BindTextureUnit(12,t.g[4]);
                gl.UseProgram(name(p.light,Type::program));
                glDrawArrays(GL_TRIANGLES,0,3);
                stats.lampReads+=batch.count;
                gl.BindTextureUnit(11,0);
                glEnable(GL_BLEND);
                gl.BlendEquation(GL_FUNC_ADD);
                if (options.glass)
                {
                    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,t.glass);
                    glEnable(GL_DEPTH_TEST);
                    glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
                    gl.UseProgram(name(p.blend,Type::program));
                    for (auto id:family.views[i].afterWater.draws)
                    {
                        draw(work,id,u,false);
                        ++stats.surfaces;
                    }
                    glDisable(GL_DEPTH_TEST);
                }
                gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,t.sum);
                glBlendFunc(GL_ONE,GL_ONE);
                gl.BindTextureUnit(0,t.lit[1]);
                gl.BindTextureUnit(1,t.lit[2]);
                gl.UseProgram(name(add,Type::program));
                glDrawArrays(GL_TRIANGLES,0,3);
            }
        }
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
        gl.VertexArrayVertexBuffer(vao,0,0,0,vertexBytes);
        gl.VertexArrayElementBuffer(vao,0);
        gl.UseProgram(0); gl.BindVertexArray(0);
        glDisable(GL_BLEND); glDepthMask(GL_TRUE);
        if (timers.end) gl.QueryCounter(timers.end,GL_TIMESTAMP);
        Device::check("lamp packets");
        if (pending) require(pool->finish(done));
        end(r);
        last=r.serial;
        return stats;
    }
    catch (...) { d.faulted=true; throw; }
}
}
