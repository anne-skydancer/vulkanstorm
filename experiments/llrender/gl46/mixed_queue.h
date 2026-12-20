// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "moving_depth.h"
#include "raster.h"
#include "../core/mixed_submission.h"
#include "../core/world_history.h"
#include "../core/lamp_pool.h"

namespace render::gl46
{
// Two-view replay backend. Its transient FBOs and shadow
// slots are private to the queue. The device owns imported assets, program
// names, upload storage, device identity and the frame completion fence.
class MixedQueue final
{
public:
    using V=scene::Vec4;
    using Joints=std::array<V,6>;
    using Index=scene::Index;
    struct Programs { Handle fixed, geometry, light, blend; };
    struct Count
    {
        unsigned fixedFaces{}, fixedDraws{}, movingLamps{}, movingFaces{}, poseUploads{}, surfaces{};
        unsigned packets{}, lampReads{}, aliases{};
    };
    enum class Mode { independent, shared };
    struct Options { bool fixed=true, moving=true, glass=true; };
    static constexpr unsigned pitch=MovingDepth::pitch;
    static constexpr unsigned views=2, lights=2;
    static constexpr unsigned packetWidth=8;
    static constexpr unsigned vertexBytes=20*sizeof(float);
    // Texel payload, excluding driver metadata and streaming mesh storage.
    static constexpr std::uint64_t imageBytes(unsigned width,unsigned height,unsigned capacity=0)
    {
        const auto banks=capacity?std::uint64_t(capacity)+packetWidth:2*lights;
        return std::uint64_t(width)*height*views*(9*16+4) +
               std::uint64_t(pitch)*pitch*(banks*6*4+8*4);
    }
private:
    using Rows=MovingDepth::Rows;
    using Type=Device::Type;
    using Work=mixed::Submission;
    using Mask=lamps::Mask;
    using Key=lamps::Key;
    struct Beam { Rows faces[6]; V centre,colour,cone; };
    struct View { V eye,scale,depth; Joints joints; Beam lamps[2]; };
    struct Surface { V base,gloss,emission,properties,flags; };
    static_assert(sizeof(View)==1008 && sizeof(Surface)==80);
    struct Slot { GLuint image{},face[6]{}; };
    struct Target
    {
        GLuint geometry{},light{},glass{},sum{},g[5]{},depth{},lit[4]{};
    };
    struct Uniforms
    {
        std::size_t view[views]{};
        std::vector<std::array<std::size_t,6>> face;
        std::vector<Beam> beams;
        std::vector<std::size_t> surface;
    };
    Device& d;
    Api& gl;
    const unsigned w,h;
    struct ImageReservation
    {
        Device& device;
        std::uint64_t bytes;
        ImageReservation(Device& owner,Context& context,unsigned width,unsigned height,unsigned capacity)
            :device(owner),bytes(imageBytes(width,height,capacity))
        {
            device.poll();
            require(&context==&device.gl && width && height &&
                    width<=unsigned(device.maxTexture) && height<=unsigned(device.maxTexture) &&
                    device.maxBindings>14 && device.maxSamples>12 && width<=INT_MAX/16/height);
            if (capacity)
            {
                GLint layers=0;
                glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS,&layers);
                require(device.maxBindings>15 && layers>=int(packetWidth*6) && capacity<=unsigned(layers/6));
            }
            device.admit(bytes);
            device.account(bytes);
        }
        ~ImageReservation() { device.stats.committed-=bytes; }
    } reservation;
    MovingDepth proxy;
    GLuint vao{};
    std::vector<Slot> slots;
    std::optional<lamps::Pool> pool;
    Target targets[views]{};
    world::ShadowHistory history;
    lamps::Cache cache;
    std::array<Key,lights> owners{};
    std::uint64_t last{};
    static constexpr float zero[4]={},one=1;
    const Mode mode;

    static void require(bool valid)
    {
        if (!valid) throw std::invalid_argument("unsupported mixed submission");
    }
    void checkFramebuffer(GLuint fbo) const
    {
        if (gl.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("incomplete mixed framebuffer");
    }
    void framebuffer(GLuint& out,std::span<const GLuint> colour,GLuint depth=0)
    {
        gl.CreateFramebuffers(1,&out);
        GLenum buffers[5]{};
        for (GLuint i=0;i<colour.size();++i)
        {
            buffers[i]=GL_COLOR_ATTACHMENT0+i;
            gl.NamedFramebufferTexture(out,buffers[i],colour[i],0);
        }
        if (depth) gl.NamedFramebufferTexture(out,GL_DEPTH_ATTACHMENT,depth,0);
        gl.NamedFramebufferDrawBuffers(out,GLsizei(colour.size()),buffers);
        checkFramebuffer(out);
    }
    void image(GLuint& name,GLenum format,unsigned layers=0)
    {
        gl.CreateTextures(layers?GL_TEXTURE_2D_ARRAY:GL_TEXTURE_2D,1,&name);
        if (layers) gl.TextureStorage3D(name,1,format,pitch,pitch,GLsizei(layers));
        else gl.TextureStorage2D(name,1,format,w,h);
        gl.TextureParameteri(name,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        gl.TextureParameteri(name,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        gl.TextureParameteri(name,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        gl.TextureParameteri(name,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    }
    void release() noexcept
    {
        if (!d.current() || std::this_thread::get_id()!=d.thread) std::terminate();
        if (d.closed) return;
        for (auto& s:slots)
        {
            gl.DeleteFramebuffers(6,s.face);
            glDeleteTextures(1,&s.image);
        }
        for (auto& t:targets)
        {
            gl.DeleteFramebuffers(1,&t.geometry); gl.DeleteFramebuffers(1,&t.light);
            gl.DeleteFramebuffers(1,&t.glass);
            gl.DeleteFramebuffers(1,&t.sum);
            glDeleteTextures(5,t.g); glDeleteTextures(4,t.lit); glDeleteTextures(1,&t.depth);
        }
        gl.DeleteVertexArrays(1,&vao);
    }
    void start()
    {
        d.poll();
        if (!d.ring->begin(d.completed()))
        {
            d.waitUntil(d.ring->blockingSerial());
            require(d.ring->begin(d.completed()));
        }
    }
    void end(Receipt r)
    {
        require(r.serial==d.timeline.next() && r.epoch==d.identity());
        d.timeline.submit();
        d.ring->seal(r.serial);
    }
    GLuint name(Handle hnd,Type type)
    {
        auto& a=d.get(hnd,type);
        a.last=d.timeline.next();
        return a.name;
    }
    void bind(GLuint slot,std::size_t offset,GLsizeiptr size)
    {
        gl.BindBufferRange(GL_UNIFORM_BUFFER,slot,d.ring->buffer(),GLintptr(offset),size);
    }
    void baseline(unsigned width,unsigned height)
    {
        gl.ClipControl(GL_LOWER_LEFT,GL_NEGATIVE_ONE_TO_ONE);
        glDepthRange(0.,1.); glDepthFunc(GL_LESS); glDepthMask(GL_TRUE);
        glViewport(0,0,width,height); glColorMask(1,1,1,1);
        glPolygonMode(GL_FRONT_AND_BACK,GL_FILL); glFrontFace(GL_CCW);
        for (GLenum key:{GL_SCISSOR_TEST,GL_CULL_FACE,GL_DITHER,GL_STENCIL_TEST,GL_BLEND,
                         GL_POLYGON_OFFSET_FILL,GL_RASTERIZER_DISCARD,GL_SAMPLE_MASK,GL_SAMPLE_SHADING,
                         GL_SAMPLE_COVERAGE,GL_SAMPLE_ALPHA_TO_COVERAGE,GL_SAMPLE_ALPHA_TO_ONE,
                         GL_PRIMITIVE_RESTART,GL_PRIMITIVE_RESTART_FIXED_INDEX,GL_DEPTH_CLAMP,
                         GL_COLOR_LOGIC_OP,GL_FRAMEBUFFER_SRGB})
            glDisable(key);
        gl.BindSamplers(0,13,nullptr);
        glEnable(GL_DEPTH_TEST);
        gl.BindVertexArray(vao);
    }
    Uniforms pack(const Work& work,const Joints& pose,Options options)
    {
        const auto& f=work.family;
        const auto& sceneData=f.source->frame->scene;
        const auto& plan=f.lights;
        Uniforms u;
        u.surface.resize(work.materials.size());
        for (Index i=0;i<work.materials.size();++i) if (work.materials[i])
        {
            const auto& m=*work.materials[i];
            const auto& b=f.views.front().source->bindings[i].value();
            const auto& layout=b.layout;
            require(d.get(layout.vertices,Type::mesh).bytes%vertexBytes==0 &&
                    d.get(layout.indices,Type::mesh).bytes==std::uint64_t(b.indexCount)*4);
            const auto key=layout.state&255;
            const Surface s{m.base,m.specular,{m.emission[0],m.emission[1],m.emission[2],m.roughness},
                            {m.metallic,m.cutoff,(key>>5)==3?float(bool(m.emissive)):m.environment,m.brightness},
                            {float(key&31),float(key>>5),float(b.owner.slot),0}};
            u.surface[i]=d.ring->push(&s,sizeof(s));
        }
        u.beams.resize(plan.fixed.size());
        u.face.resize(plan.fixed.size());
        for (unsigned i=0;i<plan.fixed.size();++i)
        {
            const auto& light=plan.fixed.at(i);
            const auto& lamp=sceneData.objects[light.light].lamp.value();
            const auto& p=light.projection;
            require(light.demand.faces==light_work::layout(lamp.projector,p));
            auto& b=u.beams[i];
            for (unsigned j=0;j<6;++j)
            {
                b.faces[j]=MovingDepth::rows(light,j);
                if (!pool && (light.demand.faces&(1u<<j))) u.face[i][j]=d.ring->push(&b.faces[j],sizeof(Rows));
            }
            const auto& centre=sceneData.objects[light.light].transform.position;
            b.centre={centre[0],centre[1],centre[2],lamp.radius};
            b.colour={lamp.color[0],lamp.color[1],lamp.color[2],lamp.falloff};
            b.cone={float(p.tanX),float(p.tanY),float(lamp.projector),0};
        }
        for (unsigned i=0;i<views;++i)
        {
            const auto& request=plan.views.at(i);
            const auto& v=sceneData.views[request.sceneView];
            constexpr float n=.1f,farPlane=24.f,scale=1.95f;
            View block{{v.eye[0],v.eye[1],v.eye[2],i?-1.f:1.f},
                       {float(w),float(h),scale*float(h)/float(w),scale},
                       {-(farPlane+n)/(farPlane-n),-2*farPlane*n/(farPlane-n),float(options.fixed),float(options.moving)},
                       pose,{}};
            if (!pool)
            {
                require(request.ordered.size()==lights);
                for (unsigned j=0;j<lights;++j)
                    block.lamps[j]=u.beams.at(request.ordered[j].fixed);
            }
            u.view[i]=d.ring->push(&block,sizeof(block));
        }
        return u;
    }
    void draw(const Work& work,Index id,const Uniforms& u,bool solidOnly)
    {
        const auto& b=work.family.source->bindings.at(id).value();
        const auto& m=work.materials.at(id).value();
        bind(13,u.surface[id],sizeof(Surface));
        const auto& l=b.layout;
        gl.VertexArrayVertexBuffer(vao,0,name(l.vertices,Type::mesh),0,vertexBytes);
        gl.VertexArrayElementBuffer(vao,name(l.indices,Type::mesh));
        const auto atlas=name(l.atlas,Type::texture);
        if (solidOnly) gl.BindTextureUnit(0,atlas);
        else
        {
            // These four units belong to the material. A missing map
            // intentionally unbinds all targets on its own unit.
            const GLuint maps[]={atlas,
                m.packed?name(m.packed->image,Type::texture):0,
                m.normal?name(m.normal->image,Type::texture):0,
                m.emissive?name(m.emissive->image,Type::texture):0};
            gl.BindTextures(0,4,maps);
        }
        glDrawElements(GL_TRIANGLES,GLsizei(b.range.count),GL_UNSIGNED_INT,
                       reinterpret_cast<const void*>(std::uintptr_t(b.range.first)*4));
    }
    void fixed(const Work& work,Handle program,const Uniforms& u,Index i,Mask mask,Count& stats,
               Index physical=scene::none)
    {
        if (!mask) return;
        const auto& plan=work.family.lights;
        const auto& light=plan.fixed.at(i);
        light_work::Casters casters;
        if (mode==Mode::independent)
        {
            // Reference is deliberately uncached and unculled. The rasterizer
            // clips each eligible room surface to its individual light face.
            for (auto id:plan.frame->fixed)
            {
                const auto o=plan.frame->draws[id].object;
                if (o!=light.light && !std::binary_search(light.excluded.begin(),light.excluded.end(),o))
                    casters.push_back({id,mask});
            }
        }
        else casters=plan.fixedCasters(light.policy,{light.demand,mask});
        gl.UseProgram(name(program,Type::program));
        for (unsigned j=0;j<6;++j) if (mask&(1u<<j))
        {
            bind(14,u.face[i][j],sizeof(Rows));
            const GLuint fbo=slots.at(physical==scene::none?i:physical).face[j];
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
            gl.ClearNamedFramebufferfv(fbo,GL_DEPTH,0,&one);
            ++stats.fixedFaces;
            for (auto c:casters) if (c.faces&(1u<<j))
            {
                // Transmission is an independent pass. Never insert glass
                // as a solid blocker even when its alpha is close to one.
                if (plan.frame->draws[c.draw].coverage==scene::Coverage::blend) continue;
                draw(work,c.draw,u,true);
                ++stats.fixedDraws;
            }
        }
    }
    void geometry(const Work& work,unsigned i,const Uniforms& u,Programs p,Count& stats)
    {
        const auto& f=work.family;
        const auto& draws=f.views.at(i);
        const auto& t=targets[i];
        baseline(w,h);
        bind(7,u.view[i],sizeof(View));
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,t.geometry);
        gl.ClearNamedFramebufferfv(t.geometry,GL_DEPTH,0,&one);
        for (int j=0;j<5;++j) gl.ClearNamedFramebufferfv(t.geometry,GL_COLOR,j,zero);
        gl.UseProgram(name(p.geometry,Type::program));
        for (auto id:draws.solid.draws) { draw(work,id,u,false); ++stats.surfaces; }
    }
    void bindGBuffer(const Target& t)
    {
        // The middle units carry lamps, shadows and the lookup table.
        gl.BindTextures(0,4,t.g);
        const GLuint depthAndFlags[]={t.depth,t.g[4]};
        gl.BindTextures(11,2,depthAndFlags);
    }
    void eye(const Work& work,unsigned i,const Uniforms& u,Programs p,Handle lut,Options options,Count& stats)
    {
        const auto& f=work.family;
        const auto& draws=f.views.at(i);
        const auto& t=targets[i];
        geometry(work,i,u,p,stats);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,t.light);
        for (int j=0;j<4;++j) gl.ClearNamedFramebufferfv(t.light,GL_COLOR,j,zero);
        bindGBuffer(t);
        gl.BindTextureUnit(6,name(lut,Type::texture));
        for (unsigned j=0;j<lights;++j)
        {
            const auto& item=f.lights.views[i].ordered[j];
            gl.BindTextureUnit(4+j,slots[item.fixed].image);
            gl.BindTextureUnit(9+j,proxy.texture(item.moving));
            if (f.lights.frame->scene.objects[item.light].lamp->projector)
                gl.BindTextureUnit(8,name(f.cookies.at(item.light).image,Type::texture));
        }
        gl.UseProgram(name(p.light,Type::program));
        glDrawArrays(GL_TRIANGLES,0,3);
        if (options.glass)
        {
            gl.BindTextureUnit(11,0);
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,t.glass);
            glEnable(GL_DEPTH_TEST);
            glEnable(GL_BLEND);
            gl.BlendEquation(GL_FUNC_ADD);
            glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
            gl.UseProgram(name(p.blend,Type::program));
            for (auto id:draws.afterWater.draws) { draw(work,id,u,false); ++stats.surfaces; }
        }
        gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    }
public:
    MixedQueue(Device& device,Context& context,unsigned width,unsigned height,Mode route,unsigned capacity=0)
        :d(device),gl(device.gl),w(width),h(height),reservation(device,context,w,h,capacity),
         proxy(context,capacity?packetWidth:lights,capacity!=0),slots(capacity?capacity:lights),mode(route)
    {
        try
        {
            gl.CreateVertexArrays(1,&vao);
            for (unsigned i=0;i<5;++i)
            {
                gl.EnableVertexArrayAttrib(vao,i);
                gl.VertexArrayAttribFormat(vao,i,4,GL_FLOAT,GL_FALSE,i*16);
                gl.VertexArrayAttribBinding(vao,i,0);
            }
            if (capacity) pool.emplace(capacity,std::min(packetWidth,std::max(1u,capacity/2)));
            for (unsigned i=0;i<slots.size();++i)
            {
                auto& s=slots[i];
                if (!capacity || !i) image(s.image,GL_DEPTH_COMPONENT32F,capacity?6*capacity:6);
                gl.CreateFramebuffers(6,s.face);
                for (int j=0;j<6;++j)
                {
                    gl.NamedFramebufferTextureLayer(s.face[j],GL_DEPTH_ATTACHMENT,capacity?slots[0].image:s.image,
                                                    0,(capacity?int(i)*6:0)+j);
                    gl.NamedFramebufferReadBuffer(s.face[j],GL_NONE);
                    gl.NamedFramebufferDrawBuffer(s.face[j],GL_NONE);
                    checkFramebuffer(s.face[j]);
                }
            }
            for (auto& t:targets)
            {
                for (auto& a:t.g) image(a,GL_RGBA32F);
                for (auto& a:t.lit) image(a,GL_RGBA32F);
                image(t.depth,GL_DEPTH_COMPONENT32F);
                framebuffer(t.geometry,t.g,t.depth);
                if (capacity)
                {
                    framebuffer(t.light,std::span(t.lit+1,2));
                    framebuffer(t.glass,std::span(t.lit+1,1),t.depth);
                    const std::array sum={t.lit[0],t.lit[3]};
                    framebuffer(t.sum,sum);
                }
                else
                {
                    framebuffer(t.light,t.lit);
                    framebuffer(t.glass,std::span(t.lit,1),t.depth);
                }
            }
            Device::check("mixed allocation");
        }
        catch (...) { release(); throw; }
    }
    ~MixedQueue() { release(); }
    MixedQueue(const MixedQueue&)=delete;
    MixedQueue& operator=(const MixedQueue&)=delete;

    // Immutable one-level RGBA8 images. Stage a whole revision in an
    // independent slot. The caller advances Stream::complete between ticks.
    Receipt upload(texture::Stream& stream,std::span<const texture::Request> requests)
    {
        const auto r=d.nextReceipt();
        require(!requests.empty());
        std::map<Index,bool> seen;
        for (const auto& req:requests)
            require(seen.emplace(req.recipient.slot,true).second);
        std::vector<std::size_t> offsets;
        std::vector<Handle> images;
        offsets.reserve(requests.size());
        images.reserve(requests.size());
        start();
        try
        {
            for (const auto& req:requests)
            {
                const auto decoded=stream.ready(req);
                require(decoded.size()==1 && !req.firstMip && req.space==texture::Space::linear);
                offsets.push_back(d.ring->push(decoded[0].data(),decoded[0].size()));
                images.push_back(d.image({req.width,req.height,Format::rgba8}));
            }
        }
        catch (...) { d.ring->abort(); for (auto a:images) d.retire(a); throw; }
        try
        {
            d.ring->publish(GL_PIXEL_BUFFER_BARRIER_BIT);
            d.pixelState();
            gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER,d.ring->buffer());
            for (unsigned j=0;j<images.size();++j)
            {
                const auto& req=requests[j];
                auto& a=d.get(images[j],Type::texture);
                gl.TextureSubImage2D(a.name,0,0,0,req.width,req.height,GL_RGBA,GL_UNSIGNED_BYTE,
                                     reinterpret_cast<const void*>(offsets[j]));
                a.version=1; a.last=r.serial;
                d.planner.import({sync::Range::image(images[j].id),1,sync::Stage::transfer,sync::Access::transferWrite});
                ++d.stats.uploads; d.stats.bytes+=a.bytes;
            }
            gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
            Device::check("mixed upload");
            end(r);
            for (unsigned j=0;j<images.size();++j) require(stream.submit(requests[j],images[j],r));
        }
        catch (...) { d.faulted=true; throw; }
        return r;
    }

    // See lamp_queue.h for the bounded multi-light variant.
    Count executePackets(Work& work,const world::ProxyBuffer& reduced,std::span<const scene::Vec3> pts,
                         std::span<const unsigned> ix,const Joints& pose,Programs p,Handle add,Handle lut,
                         Options options,unsigned width=packetWidth,DrawTimers timers={});

    Count execute(Work& work,const world::ProxyBuffer& reduced,std::span<const scene::Vec3> pts,
                  std::span<const unsigned> ix,const Joints& pose,Programs p,Handle lut,Options options,
                  DrawTimers timers={})
    {
        auto& family=work.family;
        auto& plan=family.lights;
        require(!pool && family.source && plan.frame && family.source->frame==plan.frame &&
                work.materials.size()==plan.frame->draws.size() &&
                family.source->bindings.size()==work.materials.size());
        const auto r=family.source->use;
        require(r.epoch==d.identity() && r.serial==d.nextReceipt().serial &&
                plan.fixed.size()==lights && plan.moving.size()==lights &&
                plan.demands.size()==1 && family.views.size()==views && plan.views.size()==views);
        for (const auto& v:family.views)
            require(v.source && v.source->frame==plan.frame && v.source->use.epoch==r.epoch &&
                    v.source->use.serial==r.serial &&
                    v.source->bindings.size()==work.materials.size() &&
                    v.pending.empty() && v.beforeWater.draws.empty() && v.transmission.draws.empty());
        // The shader binds only one slide. Never alias two projectors to
        // the last cookie written to texture unit 8.
        unsigned projectors=0;
        for (const auto& f:plan.fixed)
        {
            const auto& lamp=plan.frame->scene.objects.at(f.light).lamp;
            require(lamp.has_value());
            if (lamp->projector)
            {
                ++projectors;
                require(family.cookies.contains(f.light));
            }
        }
        require(projectors==1);
        auto jobs=world::compileMoving(family,std::span(&reduced,1));
        require(jobs && jobs->size()==lights);
        for (const auto& job:*jobs) require(job.buffer==0 && job.ordinary.empty());
        for (auto& v:plan.views)
        {
            require(v.ordered.size()==lights && v.ordered[0].fixed!=v.ordered[1].fixed);
            for (auto& b:v.ordered)
                require(b.fixed<lights && b.moving<lights && plan.moving[b.moving].fixed==b.fixed &&
                        plan.fixed[b.fixed].light==b.light);
        }
        const auto policy=plan.demands.begin()->first;
        for (Index j=0;j<lights;++j)
        {
            const auto key=plan.fixed[j].demand.key;
            if (owners[j]!=key)
            {
                if (owners[j].lamp) cache.evict(owners[j]);
                owners[j]=key;
            }
        }
        Uniforms u;
        start();
        try { u=pack(work,pose,options); }
        catch (...) { d.ring->abort(); throw; }
        Count stats;
        try
        {
            d.ring->publish();
            if (timers.start) gl.QueryCounter(timers.start,GL_TIMESTAMP);
            // Upload the reduced pose once. Each output slot remains intact
            // until both consumers have been submitted, even for empty faces.
            proxy.upload(reduced,pts,ix);
            ++stats.poseUploads;
            const auto dynamic=[&]() {
                for (unsigned j=0;j<lights;++j)
                {
                    const auto& light=plan.fixed[plan.moving[j].fixed];
                    auto& job=jobs->at(j);
                    if (mode==Mode::independent)
                    {
                        job.proxies.clear();
                        for (Index k=0;k<reduced.parts.size();++k) if (reduced.parts[k].range.count)
                        {
                            const auto o=plan.compositeParts[k];
                            if (o!=light.light && !std::binary_search(light.excluded.begin(),light.excluded.end(),o))
                                job.proxies.push_back({k,light.demand.faces});
                        }
                    }
                    Mask mask=0;
                    for (auto& part:job.proxies) mask|=part.faces;
                    stats.movingFaces+=std::popcount(mask);
                    ++stats.movingLamps;
                    proxy.draw(j,light,job,reduced);
                }
            };
            if (mode==Mode::shared)
            {
                history.update(family);
                const auto pending=cache.begin(r.serial,r.epoch,policy,plan.demands.at(policy));
                std::array<Mask,lights> done{};
                baseline(pitch,pitch);
                unsigned k=0;
                for (const auto& group:pending.lights())
                {
                    fixed(work,p.fixed,u,plan.producer(policy,group),group.redraw,stats);
                    done[k++]=group.redraw;
                }
                Device::check("fixed publication");
                require(cache.finish(pending,done).size()==lights);
                dynamic();
            }
            for (unsigned i=0;i<views;++i)
            {
                if (mode==Mode::independent)
                {
                    baseline(pitch,pitch);
                    for (unsigned j=0;j<lights;++j) fixed(work,p.fixed,u,j,plan.fixed[j].demand.faces,stats);
                    dynamic();
                }
                eye(work,i,u,p,lut,options,stats);
            }
            gl.VertexArrayVertexBuffer(vao,0,0,0,vertexBytes);
            gl.VertexArrayElementBuffer(vao,0);
            gl.UseProgram(0); gl.BindVertexArray(0);
            glDisable(GL_BLEND); glDepthMask(GL_TRUE);
            if (timers.end) gl.QueryCounter(timers.end,GL_TIMESTAMP);
            Device::check("mixed draw");
            end(r);
            last=r.serial;
        }
        catch (...) { d.faulted=true; throw; }
        return stats;
    }

    // Synchronous diagnostic only. Normal submission has no readback.
    template<class Consumer> void inspect(Consumer consume)
    {
        require(last!=0);
        d.wait({d.identity(),last});
        d.pixelState();
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER,0);
        std::vector<V> data(std::size_t(w)*h);
        std::vector<float> z(data.size());
        const auto read=[&](GLuint image) {
            gl.GetTextureImage(image,0,GL_RGBA,GL_FLOAT,GLsizei(data.size()*sizeof(V)),data.data());
            consume(std::span<const V>(data));
        };
        for (const auto& t:targets)
        {
            for (int j=0;j<4;++j) read(t.g[j]);
            gl.GetTextureImage(t.depth,0,GL_DEPTH_COMPONENT,GL_FLOAT,GLsizei(z.size()*4),z.data());
            for (std::size_t i=0;i<z.size();++i) data[i]={z[i],0,0,0};
            consume(std::span<const V>(data));
            for (auto a:t.lit) read(a);
        }
        Device::check("mixed diagnostic");
    }
};
}
