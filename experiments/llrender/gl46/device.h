// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "timeline.h"
#include "upload_ring.h"
#include "../core/alpha_submission.h"
#include "../core/resource_plan.h"
#include "../core/resources.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <numeric>
#include <thread>
#include <unordered_map>

namespace render::gl46
{
struct Counters
{
    std::uint64_t uploads{}, bytes{}, waits{}, retirements{}, transitions{}, raw{}, war{}, waw{};
    std::uint64_t committed{}, highWater{}, crossFrame{};
};

// Optional caller-owned timestamp queries. Resolve only after completion.
struct DrawTimers { GLuint start{}, end{}; };

// A pass owns the consecutive sample units it declares. Build a bounded
// batch on the stack, including the default sampler state, and leave the
// other units alone. Longer lists use consecutive runs without allocating.
class SampledUnits final
{
    Api& gl;
    std::array<GLuint,16> images;
    GLuint first=0, count=0;

public:
    explicit SampledUnits(Api& api):gl(api) {}
    void add(GLuint image)
    {
        images[count++]=image;
        if (count==images.size()) flush();
    }
    void flush()
    {
        if (!count) return;
        gl.BindTextures(first,GLsizei(count),images.data());
        gl.BindSamplers(first,GLsizei(count),nullptr);
        first+=count;
        count=0;
    }
};

// Incoherent shader writes need consumer-specific visibility. GL orders
// attachment/transfer writes on this queue. The planner still retains the
// layout changes and execution dependencies for an explicit backend.
inline GLbitfield barriers(const sync::Step& step)
{
    using sync::Access;
    GLbitfield bits = 0;
    for (const auto& edge : step.edges)
    {
        const bool image = edge.range.kind==sync::Kind::image;
        if (edge.after.access==Access::storageWrite)
            bits |= image ? GL_SHADER_IMAGE_ACCESS_BARRIER_BIT : GL_SHADER_STORAGE_BARRIER_BIT;
        if (edge.before.access!=Access::storageWrite) continue;
        switch (edge.after.access)
        {
        case Access::sample: bits |= GL_TEXTURE_FETCH_BARRIER_BIT; break;
        case Access::uniform: bits |= GL_UNIFORM_BARRIER_BIT; break;
        case Access::vertex: bits |= GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT; break;
        case Access::index: bits |= GL_ELEMENT_ARRAY_BARRIER_BIT; break;
        case Access::indirect: bits |= GL_COMMAND_BARRIER_BIT; break;
        case Access::transferRead:
        case Access::transferWrite: bits |= image ? GL_TEXTURE_UPDATE_BARRIER_BIT : GL_BUFFER_UPDATE_BARRIER_BIT; break;
        case Access::storageRead:
        case Access::storageWrite: bits |= image ? GL_SHADER_IMAGE_ACCESS_BARRIER_BIT : GL_SHADER_STORAGE_BARRIER_BIT; break;
        case Access::depthWrite:
        case Access::colorAccumulate:
        case Access::colorWrite: bits |= GL_FRAMEBUFFER_BARRIER_BIT; break;
        }
    }
    return bits;
}

class Device final
{
    friend class RasterQueue;
    friend class MixedQueue;
    friend class WindowSurface;
    friend class GeometryCheck;
    friend class SunCheck;
    friend class AlphaMeasure;
    friend class OwnedAlpha;
    friend class AlphaIndirect;
    friend class GeometryArena;
    using Serial = std::uint64_t;
    using Ring = UploadRing<Api>;
    enum class Type { texture, program, pack, mesh };
    struct Allocation
    {
        Type type;
        GLuint name{}, fbo{};
        Image desc{};
        Serial bytes{}, last{}, version{};
        bool retired = false;
    };

    static Serial newEpoch()
    {
        static std::atomic<Serial> identity{1};
        return identity.fetch_add(1,std::memory_order_relaxed);
    }
    Api& gl;
    const std::thread::id thread = std::this_thread::get_id();
    const std::function<bool()> current;
    const Serial epoch = newEpoch();
    const Serial budget;
    Serial nextId = 1;
    Timeline timeline;
    sync::Planner planner;
    std::unordered_map<Serial,Allocation> objects;
    std::vector<Serial> retired;
    std::unique_ptr<Ring> ring;
    GLint maxTexture{}, maxSamples{}, maxBlock{}, maxBindings{};
    GLuint vao{};
    bool closed = false, faulted = false;
    Counters stats;

    void resetCheck()
    {
        if (gl.GetGraphicsResetStatus()==GL_NO_ERROR) return;
        // A reset invalidates every outstanding receipt. The host must
        // dispose of the context and rebuild from CPU records in a new epoch.
        timeline.abandonOnReset();
        ring->abandonOnReset();
        closed=true;
        throw std::runtime_error("graphics reset, recreate context and device");
    }

    void owner() const
    {
        if (std::this_thread::get_id()!=thread || !current())
            throw std::logic_error("wrong GL context or submit thread");
        if (closed || faulted) throw std::logic_error("device unavailable");
    }
    static void check(const char* operation)
    {
        if (glGetError()!=GL_NO_ERROR) throw std::runtime_error(operation);
    }
    Allocation& get(Handle h, Type type)
    {
        const auto i = objects.find(h.id);
        if (h.epoch!=epoch || i==objects.end() || i->second.retired || i->second.type!=type)
            throw std::logic_error("invalid, foreign or retired handle");
        return i->second;
    }
    void admit(Serial bytes) const
    {
        if (bytes>budget-stats.committed) throw std::length_error("resource budget");
    }
    void account(Serial bytes)
    {
        stats.committed+=bytes;
        stats.highWater=std::max(stats.highWater,stats.committed);
    }
    Handle keep(Allocation a)
    {
        const auto id=nextId++;
        objects.emplace(id,a);
        account(a.bytes);
        return {epoch,id};
    }
    void destroy(Allocation& a)
    {
        if (a.fbo) gl.DeleteFramebuffers(1,&a.fbo);
        if (a.type==Type::texture) glDeleteTextures(1,&a.name);
        if (a.type==Type::program) gl.DeleteProgram(a.name);
        if (a.type==Type::pack || a.type==Type::mesh) gl.DeleteBuffers(1,&a.name);
    }
    void collect()
    {
        std::erase_if(retired,[&](Serial id){
            auto& a=objects.at(id);
            if (a.last>timeline.completed()) return false;
            if (a.type!=Type::program) planner.retire(id,timeline.completed());
            destroy(a);
            stats.committed-=a.bytes;
            objects.erase(id);
            ++stats.retirements;
            return true;
        });
    }
    void lower(const sync::Step& step)
    {
        for (const auto& e : step.edges)
        {
            stats.raw+=e.hazard==sync::Hazard::RAW;
            stats.war+=e.hazard==sync::Hazard::WAR;
            stats.waw+=e.hazard==sync::Hazard::WAW;
            stats.crossFrame+=e.before.submission!=e.after.submission;
        }
        stats.transitions+=step.transitions.size();
        if (auto bits=barriers(step)) gl.MemoryBarrier(bits);
    }
    static void pixelState()
    {
        for (GLenum key : {GL_UNPACK_ALIGNMENT,GL_PACK_ALIGNMENT}) glPixelStorei(key,1);
        for (GLenum key : {GL_UNPACK_ROW_LENGTH,GL_PACK_ROW_LENGTH,GL_UNPACK_SKIP_ROWS,GL_PACK_SKIP_ROWS,
                          GL_UNPACK_SKIP_PIXELS,GL_PACK_SKIP_PIXELS,GL_UNPACK_SWAP_BYTES,GL_PACK_SWAP_BYTES})
            glPixelStorei(key,0);
    }
    void baseline(const Allocation& target)
    {
        gl.ClipControl(GL_LOWER_LEFT,GL_NEGATIVE_ONE_TO_ONE);
        gl.BindFramebuffer(GL_FRAMEBUFFER,target.fbo);
        gl.BindVertexArray(vao);
        glViewport(0,0,target.desc.width,target.desc.height);
        for (GLenum state : {GL_BLEND,GL_SCISSOR_TEST,GL_DITHER,GL_DEPTH_TEST,GL_STENCIL_TEST,GL_CULL_FACE,
                             GL_RASTERIZER_DISCARD,GL_COLOR_LOGIC_OP,GL_FRAMEBUFFER_SRGB,GL_SAMPLE_MASK,
                             GL_SAMPLE_COVERAGE,GL_SAMPLE_ALPHA_TO_COVERAGE,GL_POLYGON_OFFSET_FILL})
            glDisable(state);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
        glDepthRange(0,1);
    }
    void waitUntil(Serial serial)
    {
        if (serial>timeline.completed())
        {
            ++stats.waits;
            timeline.wait(serial);
        }
        collect();
    }

public:
    // The host owns the surface. Its dispatch and context must outlive us.
    template<class Context>
    Device(Context& context, Serial maxBytes, std::size_t uploadSlot, bool coherent)
        : gl(context),current([&context]{return context.current();}),budget(maxBytes),timeline(gl)
    {
        owner();
        GLint alignment=0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE,&maxTexture);
        glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS,&maxSamples);
        glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE,&maxBlock);
        glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS,&maxBindings);
        glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT,&alignment);
        check("GL limits");
        if (alignment<=0 || maxTexture<1 || maxSamples<8 || maxBlock<256 || maxBindings<1)
            throw std::runtime_error("insufficient device limits");
        const auto align=std::lcm(std::size_t(alignment),sizeof(float));
        if (!uploadSlot || uploadSlot>budget/3 || uploadSlot%align)
            throw std::invalid_argument("unaligned or invalid upload slot");
        ring=std::make_unique<Ring>(gl,uploadSlot,3,align,coherent);
        account(uploadSlot*3);
        gl.CreateVertexArrays(1,&vao);
        if (!vao) throw std::runtime_error("empty VAO unavailable");
    }
    Device(const Device&)=delete;
    Device& operator=(const Device&)=delete;
    ~Device()
    {
        if (closed) return;
        if (std::this_thread::get_id()!=thread || !current()) std::terminate();
        try { close(); }
        catch (...) { if (!closed) release(); }
    }
    const Counters& counters() const { owner(); return stats; }
    // The viewer lends the current VAO, program, texture and palette state
    // for this call only. A false result always precedes any GL submission.
    bool submitAlpha(const alpha_submission::Command& cmd) noexcept
    {
        if (!cmd.count || cmd.count>0x7fffffffu || cmd.count%3 ||
            (cmd.indexBytes!=2 && cmd.indexBytes!=4) || cmd.byteOffset()>UINTPTR_MAX ||
            closed || faulted || std::this_thread::get_id()!=thread || !current()) return false;
        gl.DrawElementsBaseVertex(GL_TRIANGLES,GLsizei(cmd.count),
            cmd.indexBytes==2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT,
            reinterpret_cast<const void*>(std::uintptr_t(cmd.byteOffset())),0);
        return true;
    }
    Serial identity() const { return epoch; }
    Receipt nextReceipt() const { owner(); return {epoch,timeline.next()}; }
    Serial completed() const { owner(); return timeline.completed(); }
    void poll() { owner(); resetCheck(); timeline.poll(); collect(); }
    void wait(Receipt receipt)
    {
        owner();
        if (receipt.epoch!=epoch || !receipt.serial) throw std::logic_error("invalid receipt");
        resetCheck();
        waitUntil(receipt.serial);
    }
    void retire(Handle handle)
    {
        owner();
        if (handle.epoch!=epoch || !objects.contains(handle.id) || objects.at(handle.id).retired)
            throw std::logic_error("double or foreign retirement");
        retired.push_back(handle.id);
        objects.at(handle.id).retired=true;
        collect();
    }
    Handle image(Image desc)
    {
        owner();
        resetCheck();
        if (!desc.width || !desc.height || std::max(desc.width,desc.height)>std::uint32_t(maxTexture))
            throw std::invalid_argument("invalid texture extent");
        GLenum internal=0;
        Serial stride=0;
        switch (desc.format)
        {
        case Format::rgba8: internal=GL_RGBA8; stride=4; break;
        case Format::rgba16f: internal=GL_RGBA16F; stride=8; break;
        case Format::rgba32f: internal=GL_RGBA32F; stride=16; break;
        case Format::depth32f: internal=GL_DEPTH_COMPONENT32F; stride=4; break;
        case Format::depth24: internal=GL_DEPTH_COMPONENT24; stride=4; break;
        default: throw std::invalid_argument("unsupported format");
        }
        const bool depth=depthFormat(desc.format);
        Allocation a{Type::texture,0,0,desc,stride*desc.width*desc.height};
        admit(a.bytes);
        GLint support=0;
        gl.GetInternalformativ(GL_TEXTURE_2D,internal,GL_INTERNALFORMAT_SUPPORTED,1,&support);
        if (!support) throw std::runtime_error("unsupported storage");
        if (desc.linear)
        {
            gl.GetInternalformativ(GL_TEXTURE_2D,internal,GL_FILTER,1,&support);
            if (!support) throw std::runtime_error("unsupported filtering");
        }
        try
        {
            gl.CreateTextures(GL_TEXTURE_2D,1,&a.name);
            gl.TextureStorage2D(a.name,1,internal,desc.width,desc.height);
            for (GLenum param : {GL_TEXTURE_MIN_FILTER,GL_TEXTURE_MAG_FILTER})
                gl.TextureParameteri(a.name,param,desc.linear ? GL_LINEAR : GL_NEAREST);
            for (GLenum param : {GL_TEXTURE_WRAP_S,GL_TEXTURE_WRAP_T})
                gl.TextureParameteri(a.name,param,GL_CLAMP_TO_EDGE);
            if (desc.attachment)
            {
                gl.CreateFramebuffers(1,&a.fbo);
                gl.NamedFramebufferTexture(a.fbo,depth ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0,a.name,0);
                gl.NamedFramebufferDrawBuffer(a.fbo,depth ? GL_NONE : GL_COLOR_ATTACHMENT0);
                gl.NamedFramebufferReadBuffer(a.fbo,depth ? GL_NONE : GL_COLOR_ATTACHMENT0);
                if (gl.CheckNamedFramebufferStatus(a.fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
                    throw std::runtime_error("incomplete target");
            }
            check("texture or target allocation");
            planner.image(nextId);
            return keep(a);
        }
        catch (...) { destroy(a); throw; }
    }

    // Build an entire program privately. Publish a handle only after the
    // application's reflected interface check, leaving prior programs intact.
    Handle program(const std::string& vertex, const std::string& fragment,
                   const std::function<void(GLuint)>& validate)
    {
        owner();
        resetCheck();
        Allocation a{Type::program,gl.CreateProgram()};
        const auto attach=[&](GLenum kind,const std::string& text) {
            const auto shader=gl.CreateShader(kind);
            if (!shader) throw std::runtime_error("shader object");
            const char* data=text.c_str();
            gl.ShaderSource(shader,1,&data,nullptr);
            gl.CompileShader(shader);
            GLint ok=0;
            gl.GetShaderiv(shader,GL_COMPILE_STATUS,&ok);
            char log[4096]{};
            if (!ok) gl.GetShaderInfoLog(shader,sizeof log,nullptr,log);
            else gl.AttachShader(a.name,shader);
            gl.DeleteShader(shader);
            if (!ok) throw std::runtime_error(log);
        };
        try
        {
            attach(GL_VERTEX_SHADER,vertex);
            attach(GL_FRAGMENT_SHADER,fragment);
            gl.LinkProgram(a.name);
            GLint ok=0;
            gl.GetProgramiv(a.name,GL_LINK_STATUS,&ok);
            if (!ok)
            {
                char log[4096]{};
                gl.GetProgramInfoLog(a.name,sizeof log,nullptr,log);
                throw std::runtime_error(log);
            }
            validate(a.name);
            check("program interface");
            return keep(a);
        }
        catch (...) { destroy(a); throw; }
    }

    // One full-screen colour pass with optional uploads and a deferred pack.
    // The slot includes its uniform block. No caller-owned CPU pointer survives.
    Readback draw(Handle pipeline, Handle target, std::span<const Handle> textures,
                  std::span<const Upload> uploads, std::span<const std::byte> uniform,
                  bool readPixels, const std::function<void(GLuint)>& setup={}, GLuint uniformSlot=0,
                  DrawTimers timers={}, ColorOutput color={})
    {
        using sync::Use;
        using sync::Range;
        using sync::Stage;
        using sync::Access;
        poll();
        auto& dst=get(target,Type::texture);
        auto& prog=get(pipeline,Type::program);
        if (color.accumulate && !dst.version)
            throw std::invalid_argument("no previous color to accumulate");
        if (!dst.fbo || depthFormat(dst.desc.format) || textures.size()>std::size_t(maxSamples)
            || uniform.empty() || uniform.size()>std::size_t(maxBlock) || uniformSlot>=GLuint(maxBindings))
            throw std::invalid_argument("invalid draw layout");
        const auto serial=timeline.next();
        const Serial bytes=Serial(dst.desc.width)*dst.desc.height*16;
        if (readPixels)
        {
            if (bytes>INT_MAX) throw std::length_error("readback too large");
            admit(bytes);
        }
        std::vector<Use> copies,reads;
        std::vector<std::size_t> offsets;
        for (const auto& upload : uploads)
        {
            auto& tex=get(upload.image,Type::texture);
            const auto channels=depthFormat(tex.desc.format) ? 1u : 4u;
            if (upload.image==target || upload.texels.size()!=Serial(tex.desc.width)*tex.desc.height*channels ||
                std::any_of(copies.begin(),copies.end(),[&](const Use& use){return use.range.id==upload.image.id;}))
                throw std::invalid_argument("bad or duplicate texture upload");
            copies.push_back({Range::image(upload.image.id),serial,Stage::transfer,Access::transferWrite});
        }
        for (auto texture : textures)
        {
            const auto& tex=get(texture,Type::texture);
            const auto dirty=std::any_of(copies.begin(),copies.end(),[&](const Use& u){return u.range.id==texture.id;});
            if (texture==target || (!tex.version && !dirty))
                throw std::invalid_argument("attachment feedback or uninitialized texture");
            reads.push_back({Range::image(texture.id),dirty ? serial : tex.version,Stage::fragment,Access::sample});
        }
        reads.push_back({Range::image(target.id),serial,Stage::colorOutput,
                         color.accumulate ? Access::colorAccumulate : Access::colorWrite});
        if (setup) setup(prog.name);

        if (!ring->begin(timeline.completed()))
        {
            waitUntil(ring->blockingSerial());
            if (!ring->begin(timeline.completed())) throw std::runtime_error("upload pressure");
        }
        std::size_t constants=0;
        try
        {
            for (const auto& upload : uploads)
                offsets.push_back(ring->push(upload.texels.data(),upload.texels.size_bytes()));
            constants=ring->push(uniform.data(),uniform.size());
        }
        catch (...) { ring->abort(); throw; }
        Readback result{{epoch,serial},{}};
        try
        {
            ring->publish();
            pixelState();
            if (!copies.empty())
            {
                lower(planner.step(serial,copies));
                gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER,ring->buffer());
                for (std::size_t i=0; i<uploads.size(); ++i)
                {
                    auto& tex=get(uploads[i].image,Type::texture);
                    const auto format=depthFormat(tex.desc.format) ? GL_DEPTH_COMPONENT : GL_RGBA;
                    gl.TextureSubImage2D(tex.name,0,0,0,tex.desc.width,tex.desc.height,format,GL_FLOAT,
                                         reinterpret_cast<const void*>(offsets[i]));
                    tex.version=tex.last=serial;
                    ++stats.uploads;
                    stats.bytes+=uploads[i].texels.size_bytes();
                }
                gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
            }
            lower(planner.step(serial,reads));
            baseline(dst);
            gl.UseProgram(prog.name);
            gl.BindBufferRange(GL_UNIFORM_BUFFER,uniformSlot,ring->buffer(),constants,uniform.size());
            SampledUnits sampled(gl);
            for (auto texture:textures)
            {
                auto& tex=get(texture,Type::texture);
                sampled.add(tex.name);
                tex.last=serial;
            }
            sampled.flush();
            if (color.accumulate)
            {
                glEnable(GL_BLEND);
                gl.BlendEquation(GL_FUNC_ADD);
                glBlendFunc(GL_ONE,GL_ONE);
            }
            else gl.ClearNamedFramebufferfv(dst.fbo,GL_COLOR,0,color.clear.data());
            if (timers.start) gl.QueryCounter(timers.start,GL_TIMESTAMP);
            glDrawArrays(GL_TRIANGLES,0,3);
            if (timers.end) gl.QueryCounter(timers.end,GL_TIMESTAMP);
            prog.last=dst.version=dst.last=serial;
            gl.BindFramebuffer(GL_FRAMEBUFFER,0);
            gl.UseProgram(0);
            if (readPixels)
            {
                Allocation pack{Type::pack,0,0,{},bytes,serial};
                gl.CreateBuffers(1,&pack.name);
                gl.NamedBufferStorage(pack.name,bytes,nullptr,GL_MAP_READ_BIT);
                try { check("pack allocation"); result.buffer=keep(pack); }
                catch (...) { destroy(pack); throw; }
                planner.buffer(result.buffer.id,bytes);
                lower(planner.step(serial,{
                    {Range::image(target.id),serial,Stage::transfer,Access::transferRead},
                    {Range::buffer(result.buffer.id,0,bytes),serial,Stage::transfer,Access::transferWrite}
                }));
                gl.BindBuffer(GL_PIXEL_PACK_BUFFER,pack.name);
                gl.GetTextureImage(dst.name,0,GL_RGBA,GL_FLOAT,static_cast<GLsizei>(bytes),nullptr);
                gl.BindBuffer(GL_PIXEL_PACK_BUFFER,0);
            }
            check("GL draw or readback");
            timeline.submit();
            ring->seal(serial);
            return result;
        }
        catch (...)
        {
            // A partial submission cannot be rewound or reused. Stop admission.
            faulted=true;
            throw;
        }
    }

    bool consume(Readback ticket, std::span<float> output)
    {
        owner();
        auto& pack=get(ticket.buffer,Type::pack);
        if (pack.bytes!=output.size_bytes() || ticket.completion.epoch!=epoch || pack.last!=ticket.completion.serial)
            throw std::invalid_argument("invalid readback destination or receipt");
        poll();
        if (pack.last>timeline.completed()) return false;
        gl.GetNamedBufferSubData(pack.name,0,pack.bytes,output.data());
        check("GL pack read");
        retire(ticket.buffer);
        return true;
    }

    void close()
    {
        if (closed) return;
        owner();
        resetCheck();
        waitUntil(timeline.submitted());
        if (!ring->close(timeline.completed())) throw std::runtime_error("upload storage corrupt");
        release();
        check("device teardown");
    }
private:
    void release() noexcept
    {
        gl.UseProgram(0);
        gl.BindFramebuffer(GL_FRAMEBUFFER,0);
        gl.BindVertexArray(0);
        gl.DeleteVertexArrays(1,&vao);
        for (auto& pair : objects) destroy(pair.second);
        objects.clear();
        ring.reset();
        closed=true;
    }
};
} // namespace render::gl46
