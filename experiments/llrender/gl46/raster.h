// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include "../core/presentation.h"
#include <optional>

namespace render::gl46
{
// Direct-list control for indexed opaque, depth-only, blended and fullscreen
// passes. All attachments start with a clear. Blends consume earlier draws
// in the same pass, never an implicit previous image version.
struct RasterPass
{
    struct Draw { unsigned first, count; };
    Handle program{};
    std::span<const std::byte> constants{};
    std::vector<Draw> draws{}; // indexed triangle lists, otherwise fullscreen
    bool over=false;
    std::optional<std::array<GLint,4>> scissor{};
    std::array<float,4> clear{};
    std::function<void(GLuint)> setup{}; // uniforms for imported GL programs
    DrawTimers timers{};
    // Opt in only for one compatible layout with no per-call uniforms.
    // The direct list remains the comparison and single-draw fallback.
    bool indirect=false;
};

class RasterQueue final
{
    using Type=Device::Type;
    using Serial=Device::Serial;
    using Allocation=Device::Allocation;
    Device& d;
    Api& gl;
    GLuint fbo{},vao{};
    std::uint64_t batches{},ranges{},spills{};
    static constexpr unsigned maxColors=4;
    struct Targets
    {
        std::array<GLuint,maxColors> colors{};
        GLuint depth{}, count{};
        Handle extent{};
    };

    void begin(const RasterPass& cmd,const Targets& t)
    {
        // The matched Firestorm projections both use NDC [-1,+1], window
        // [0,1], near=0. Re-establish the complete convention every pass,
        // including depthless passes following a sun or G-buffer draw.
        d.baseline(d.get(t.extent,Type::texture));
        glDepthMask(t.depth?GL_TRUE:GL_FALSE);
        glDepthFunc(GL_LESS);
        GLenum buffers[maxColors];
        for (unsigned j=0;j<maxColors;++j)
        {
            buffers[j]=GL_COLOR_ATTACHMENT0+j;
            gl.NamedFramebufferTexture(fbo,buffers[j],t.colors[j],0);
        }
        gl.NamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,t.depth,0);
        gl.NamedFramebufferReadBuffer(fbo,GL_NONE);
        gl.NamedFramebufferDrawBuffers(fbo,t.count,buffers);
        if (gl.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("incomplete raster target");
        gl.BindFramebuffer(GL_FRAMEBUFFER,fbo);
        glDisable(GL_PRIMITIVE_RESTART);
        glDisable(GL_PRIMITIVE_RESTART_FIXED_INDEX);
        glDisable(GL_DEPTH_CLAMP);
        for (unsigned j=0;j<t.count;++j) gl.ClearNamedFramebufferfv(fbo,GL_COLOR,j,cmd.clear.data());
        if (t.depth)
        {
            glEnable(GL_DEPTH_TEST);
            const float farPlane=1.f;
            gl.ClearNamedFramebufferfv(fbo,GL_DEPTH,0,&farPlane);
        }
        if (cmd.over)
        {
            glEnable(GL_BLEND);
            gl.BlendEquation(GL_FUNC_ADD);
            glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
        }
        if (cmd.scissor)
        {
            const auto& r=*cmd.scissor;
            glEnable(GL_SCISSOR_TEST);
            glScissor(r[0],r[1],r[2],r[3]);
        }
    }

    output::Packed pack(Handle image,Serial serial)
    {
        const auto& src=d.get(image,Type::texture);
        const bool depth=src.desc.format==Format::depth32f;
        const Serial bytes=Serial(src.desc.width)*src.desc.height*(depth?4:16);
        if (bytes>INT_MAX) throw std::length_error("large raster readback");
        d.admit(bytes);
        Allocation transfer{Type::pack,0,0,{},bytes,serial};
        gl.CreateBuffers(1,&transfer.name);
        gl.NamedBufferStorage(transfer.name,bytes,nullptr,GL_MAP_READ_BIT);
        Handle buffer;
        try { d.check("pack storage"); buffer=d.keep(transfer); }
        catch (...) { d.destroy(transfer); throw; }
        using namespace sync;
        d.planner.buffer(buffer.id,bytes);
        d.lower(d.planner.step(serial,{
            {Range::image(image.id),src.version,Stage::transfer,sync::Access::transferRead},
            {Range::buffer(buffer.id,0,bytes),serial,Stage::transfer,sync::Access::transferWrite}}));
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER,transfer.name);
        gl.GetTextureImage(src.name,0,depth?GL_DEPTH_COMPONENT:GL_RGBA,GL_FLOAT,GLsizei(bytes),nullptr);
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER,0);
        return {{{image.epoch,serial},buffer},image,src.desc.width,src.desc.height,depth?1u:4u};
    }

public:
    std::uint64_t indirectCalls() const { return batches; }
    std::uint64_t indirectRanges() const { return ranges; }
    std::uint64_t directFallbacks() const { return spills; }
    using Table=std::unordered_map<std::string,Handle>;
    // Fixed interleaved float4 layout, immutable buffers and 32-bit indices.
    explicit RasterQueue(Device& device):d(device),gl(device.gl)
    {
        d.poll();
        gl.CreateFramebuffers(1,&fbo);
        gl.CreateVertexArrays(1,&vao);
        for (GLuint i=0;i<4;++i)
        {
            gl.EnableVertexArrayAttrib(vao,i);
            gl.VertexArrayAttribFormat(vao,i,4,GL_FLOAT,GL_FALSE,16*i);
            gl.VertexArrayAttribBinding(vao,i,0);
        }
        try { d.check("raster objects"); }
        catch (...)
        {
            gl.DeleteVertexArrays(1,&vao);
            gl.DeleteFramebuffers(1,&fbo);
            throw;
        }
    }
    RasterQueue(const RasterQueue&)=delete;
    RasterQueue& operator=(const RasterQueue&)=delete;
    ~RasterQueue()
    {
        if (d.closed) return;
        if (!d.current() || std::this_thread::get_id()!=d.thread) std::terminate();
        gl.DeleteVertexArrays(1,&vao);
        gl.DeleteFramebuffers(1,&fbo);
    }

    Handle immutable(std::span<const std::byte> data)
    {
        d.poll();
        if (data.empty() || data.size()>INT_MAX) throw std::invalid_argument("mesh size");
        d.admit(data.size());
        Allocation a{Type::mesh,0,0,{},data.size(),0,1};
        gl.CreateBuffers(1,&a.name);
        gl.NamedBufferStorage(a.name,GLsizeiptr(a.bytes),data.data(),0);
        Handle h;
        try { d.check("mesh storage"); h=d.keep(a); }
        catch (...) { d.destroy(a); throw; }
        d.planner.buffer(h.id,a.bytes);
        d.planner.import({sync::Range::buffer(h.id,0,a.bytes),1,sync::Stage::transfer,sync::Access::transferWrite});
        ++d.stats.uploads;
        d.stats.bytes+=a.bytes;
        return h;
    }

    void upload(Upload data)
    {
        d.poll();
        auto& dst=d.get(data.image,Type::texture);
        if (dst.version || dst.desc.format==Format::depth32f ||
            data.texels.size()!=Serial(dst.desc.width)*dst.desc.height*4)
            throw std::invalid_argument("expected fresh RGBA import");
        d.pixelState();
        gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
        gl.TextureSubImage2D(dst.name,0,0,0,dst.desc.width,dst.desc.height,GL_RGBA,GL_FLOAT,data.texels.data());
        d.check("raster texture");
        dst.version=1;
        d.planner.import({sync::Range::image(data.image.id),1,sync::Stage::transfer,sync::Access::transferWrite});
        ++d.stats.uploads;
        d.stats.bytes+=data.texels.size_bytes();
    }

    // One compiled graph, one ring slot, one completion fence. Validate the
    // entire physical graph before issuing any commands. Readbacks are explicit
    // transfer operations on chosen outputs and have ordinary device receipts.
    std::vector<output::Packed> execute(std::span<const Pass> passes,const Plan& plan,const Table& table,
                                  std::span<const RasterPass> commands,std::span<const Handle> taps)
    {
        d.poll();
        namespace s=render::sync;
        const auto serial=d.timeline.next();
        if (commands.size()!=passes.size() || plan.empty()) throw std::invalid_argument("raster command count");
        std::vector<std::vector<s::Use>> uses(passes.size());
        std::vector<Targets> targets(passes.size());
        std::vector<Handle> outputs;
        for (const auto& step:plan)
        {
            const auto p=step.pass;
            if (p>=passes.size()) throw std::invalid_argument("raster pass index");
            const auto& pass=passes[p];
            const auto& cmd=commands[p];
            d.get(cmd.program,Type::program);
            if (cmd.constants.empty() || cmd.constants.size()>std::size_t(d.maxBlock) || d.maxBindings<=7 ||
                (cmd.scissor && ((*cmd.scissor)[2]<0 || (*cmd.scissor)[3]<0)))
                throw std::invalid_argument("raster constants or clip");
            unsigned samples=0;
            Handle vertex{},index{};
            for (const auto& input:pass.reads)
            {
                const auto h=table.at(input.name);
                if (input.access==Access::vertex || input.access==Access::index)
                {
                    const bool v=input.access==Access::vertex;
                    auto& stream=v?vertex:index;
                    const auto& a=d.get(h,Type::mesh);
                    if (stream.id || a.bytes%(v?64:4)) throw std::invalid_argument("mesh layout");
                    stream=h;
                    uses[p].push_back({s::Range::buffer(h.id,0,a.bytes),a.version,s::Stage::vertexInput,
                                       v?s::Access::vertex:s::Access::index});
                }
                else
                {
                    if (input.access!=Access::sample || ++samples>unsigned(d.maxSamples))
                        throw std::invalid_argument("non-graphics input");
                    auto version=d.get(h,Type::texture).version;
                    if (std::find(outputs.begin(),outputs.end(),h)!=outputs.end()) version=serial;
                    uses[p].push_back({s::Range::image(h.id),version,s::Stage::fragment,s::Access::sample});
                }
            }
            if (bool(index.id)!=bool(vertex.id) || (!index.id && !cmd.draws.empty()))
                throw std::invalid_argument("incomplete mesh");
            if (cmd.draws.size()>INT_MAX || (cmd.indirect && !index.id))
                throw std::invalid_argument("invalid indirect list");
            for (auto draw:cmd.draws)
                if (draw.count%3 || !draw.count || draw.count>INT_MAX ||
                    Serial(draw.first)+draw.count>d.get(index,Type::mesh).bytes/4)
                    throw std::invalid_argument("index range");
            auto& target=targets[p];
            for (const auto& output:pass.writes)
            {
                const auto h=table.at(output.name);
                const auto& a=d.get(h,Type::texture);
                const bool depth=output.writer==Write::depth;
                if (!target.extent.id) target.extent=h;
                const auto& e=d.get(target.extent,Type::texture).desc;
                if (!a.fbo || a.desc.width!=e.width || a.desc.height!=e.height ||
                    (a.desc.format==Format::depth32f)!=depth || (depth ? target.depth!=0 : target.count==maxColors) ||
                    (!depth && output.writer!=Write::color) || std::find(outputs.begin(),outputs.end(),h)!=outputs.end())
                    throw std::invalid_argument("incompatible raster attachments");
                outputs.push_back(h);
                if (depth) target.depth=a.name;
                else target.colors[target.count++]=a.name;
                uses[p].push_back({s::Range::image(h.id),serial,depth?s::Stage::depthTests:s::Stage::colorOutput,
                                   depth?s::Access::depthWrite:s::Access::colorWrite});
            }
            if (!target.extent.id || (cmd.over && (!target.count || target.depth)))
                throw std::invalid_argument("unsupported raster target");
        }
        Serial bytes=0;
        for (auto h:taps)
        {
            if (std::find(outputs.begin(),outputs.end(),h)==outputs.end())
                throw std::invalid_argument("tap must be a live output");
            const auto& a=d.get(h,Type::texture).desc;
            bytes+=Serial(a.width)*a.height*(a.format==Format::depth32f?4:16);
            d.admit(bytes);
        }
        auto trial=d.planner;
        const auto steps=trial.plan(serial,plan,uses);
        auto& ring=*d.ring;
        if (!ring.begin(d.timeline.completed()))
        {
            // Complete first, collect retired resources only after adopting
            // the new planner. No retired allocation is a legal binding.
            d.timeline.wait(ring.blockingSerial());
            ++d.stats.waits;
            if (!ring.begin(d.timeline.completed())) throw std::runtime_error("raster ring pressure");
        }
        std::vector<std::size_t> offsets;
        std::vector<std::optional<std::size_t>> indirect;
        std::vector<std::array<GLuint,5>> arguments;
        try
        {
            // Reserve every mandatory constant block before considering
            // optional command storage. A crowded slot can always use the
            // original draw order when the direct submission would fit.
            for (const auto& step:plan)
            {
                const auto data=commands[step.pass].constants;
                offsets.push_back(ring.push(data.data(),data.size()));
            }
            for (std::size_t j=0;j<plan.size();++j)
            {
                const auto& cmd=commands[plan[j].pass];
                if (cmd.indirect && cmd.draws.size()>1)
                {
                    // Same five words as VkDrawIndexedIndirectCommand.
                    // Indices already address the packed vertex array.
                    arguments.clear();
                    for (auto draw:cmd.draws) arguments.push_back({draw.count,1u,draw.first,0u,0u});
                    std::size_t offset;
                    try { offset=ring.push(arguments.data(),std::span(arguments).size_bytes()); }
                    catch (const std::length_error&) { ++spills; continue; }
                    if (offset%4) throw std::invalid_argument("unaligned indirect batch");
                    if (indirect.empty()) indirect.resize(plan.size());
                    indirect[j]=offset;
                }
            }
        }
        catch (...) { ring.abort(); throw; }
        try
        {
            d.planner=std::move(trial);
            ring.publish(GL_UNIFORM_BARRIER_BIT | (indirect.empty()?0:GL_COMMAND_BARRIER_BIT));
            d.pixelState();
            for (std::size_t j=0;j<plan.size();++j)
            {
                const auto p=plan[j].pass;
                const auto& cmd=commands[p];
                auto& program=d.get(cmd.program,Type::program);
                d.lower(steps[j]);
                begin(cmd,targets[p]);
                gl.UseProgram(program.name);
                program.last=serial;
                if (cmd.setup) cmd.setup(program.name);
                gl.BindBufferRange(GL_UNIFORM_BUFFER,7,ring.buffer(),offsets[j],cmd.constants.size());
                GLuint unit=0;
                bool mesh=false;
                for (const auto& input:passes[p].reads)
                {
                    const auto h=table.at(input.name);
                    auto& a=d.get(h,input.access==Access::sample?Type::texture:Type::mesh);
                    a.last=serial;
                    if (input.access==Access::vertex)
                    {
                        gl.VertexArrayVertexBuffer(vao,0,a.name,0,64);
                        mesh=true;
                    }
                    else if (input.access==Access::index) gl.VertexArrayElementBuffer(vao,a.name);
                    else
                    {
                        gl.BindTextureUnit(unit,a.name);
                        gl.BindSampler(unit++,0);
                    }
                }
                if (mesh) gl.BindVertexArray(vao);
                if (cmd.timers.start) gl.QueryCounter(cmd.timers.start,GL_TIMESTAMP);
                if (!indirect.empty() && indirect[j])
                {
                    gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,ring.buffer());
                    gl.MultiDrawElementsIndirect(GL_TRIANGLES,GL_UNSIGNED_INT,
                        reinterpret_cast<const void*>(*indirect[j]),GLsizei(cmd.draws.size()),0);
                    gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,0);
                    ++batches;
                    ranges+=cmd.draws.size();
                }
                else if (mesh)
                    for (auto draw:cmd.draws)
                        glDrawElements(GL_TRIANGLES,GLsizei(draw.count),GL_UNSIGNED_INT,
                                       reinterpret_cast<const void*>(std::uintptr_t(draw.first)*4));
                else glDrawArrays(GL_TRIANGLES,0,3);
                if (cmd.timers.end) gl.QueryCounter(cmd.timers.end,GL_TIMESTAMP);
                for (auto& output:passes[p].writes)
                {
                    auto& a=d.get(table.at(output.name),Type::texture);
                    a.last=a.version=serial;
                }
            }
            // Do not retain retired image or mesh storage via the queue's
            // FBO/VAO between submissions.
            gl.VertexArrayVertexBuffer(vao,0,0,0,64);
            gl.VertexArrayElementBuffer(vao,0);
            for (unsigned j=0;j<maxColors;++j)
                gl.NamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0+j,0,0);
            gl.NamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,0,0);
            gl.BindFramebuffer(GL_FRAMEBUFFER,0);
            gl.BindVertexArray(0);
            gl.UseProgram(0);
            glDisable(GL_DEPTH_TEST);
            glDepthMask(GL_TRUE);
            std::vector<output::Packed> out;
            for (auto h:taps) out.push_back(pack(h,serial));
            d.check("raster graph");
            d.timeline.submit();
            ring.seal(serial);
            return out;
        }
        catch (...) { d.faulted=true; throw; }
    }
};
}
