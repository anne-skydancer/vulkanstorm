// SPDX-License-Identifier: GPL-3.0-or-later
// Native GL API microbenchmark. Run without arguments and capture stdout as JSON.
// Handwritten test shaders only. No viewer code, presentation or CPU readback in the loop.
#include "../gl46/context_win32.h"
#include "../gl46/timeline.h"
#include "../gl46/upload_ring.h"
#include <algorithm>
#include <array>
#include <iomanip>
#include <numeric>
#include <sstream>

namespace
{
using namespace render::gl46;
using Clock = std::chrono::steady_clock;
using Tick = std::uint64_t;
constexpr GLuint ringSlots=3, draws=256, instances=4, width=draws*instances;
constexpr GLuint frames=512, warmup=64;
static_assert(frames>warmup && (frames&(frames-1))==0 && (width&(width-1))==0);

using Word4 = std::array<GLuint,4>;
struct Command
{
    GLuint count, instanceCount, firstIndex;
    GLint baseVertex;
    GLuint baseInstance;
};
static_assert(sizeof(Command)==20 && sizeof(Word4)==16);
struct Packet
{
    std::array<Word4,draws> records;
    std::array<Command,draws> commands;
};

void require(bool ok,const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

Tick elapsed(Clock::time_point start,Clock::time_point end)
{
    return static_cast<Tick>(std::chrono::duration_cast<std::chrono::nanoseconds>(end-start).count());
}

std::string summary(std::vector<Tick> ns)
{
    if (ns.empty()) return "null";
    std::sort(ns.begin(),ns.end());
    std::ostringstream s;
    s << "{\"count\":" << ns.size() << ",\"zero_samples\":" << std::count(ns.begin(),ns.end(),0)
      << ",\"total_ns\":" << std::accumulate(ns.begin(),ns.end(),Tick{})
      << ",\"median_ns\":" << ns[(ns.size()-1)/2] << ",\"p95_ns\":" << ns[(95*ns.size()-1)/100]
      << ",\"max_ns\":" << ns.back() << "}";
    return s.str();
}

std::vector<Packet> inputs()
{
    std::vector<Packet> packets(frames);
    for (GLuint frame=0;frame<frames;++frame)
    {
        for (GLuint i=0;i<draws;++i)
        {
            packets[frame].records[i]={frame,0xfab00000u+frame*draws+i,
                (i+1)*0x9e3779b9u+frame,frame*width+i*instances};
            // Each submission permutes all nonzero base instances. Reusing the
            // previous contents of any slot must change the output.
            const GLuint first=1+instances*((i*17+frame*31)%draws);
            packets[frame].commands[i]={6,instances,1,1,first};
        }
    }
    return packets;
}

GLuint program(Api& gl)
{
    // One indexed quad per integer pixel. The UBO selects its frame row.
    // The command's base instance is checked through both the built-in
    // and a real divisor-one integer attribute.
    const std::string vertex="#version 460 core\n#define DRAWS "+std::to_string(draws)+
        "\n#define INSTANCES "+std::to_string(instances)+"\n#define HEIGHT "+std::to_string(frames)+R"(
layout(location=0) in uint tag;
layout(std140,binding=0) uniform Frame { uvec4 data[DRAWS]; };
layout(location=0) flat out uvec4 payload;
void main()
{
    uint id = uint(gl_VertexID) - 1u;
    vec2 corner = vec2(id & 1u, id >> 1u);
    uvec4 rec = data[gl_DrawID];
    vec2 pixel = vec2(gl_DrawID * INSTANCES + gl_InstanceID, rec.x);
    gl_Position = vec4((pixel + corner) * (2.0 / vec2(DRAWS * INSTANCES, HEIGHT)) - 1.0, 0, 1);
    payload = uvec4(rec.x, rec.y ^ uint(gl_BaseInstance), rec.z ^ tag, rec.w + uint(gl_InstanceID));
})";
    const std::string fragment=R"(#version 460 core
layout(location=0) flat in uvec4 payload;
layout(location=0) out uvec4 result;
void main() { result=payload; }
)";
    const GLuint p=gl.CreateProgram();
    const auto attach=[&](GLenum type,const std::string& code) {
        const GLuint s=gl.CreateShader(type);
        const char* text=code.c_str();
        gl.ShaderSource(s,1,&text,nullptr);
        gl.CompileShader(s);
        GLint ok=0;
        gl.GetShaderiv(s,GL_COMPILE_STATUS,&ok);
        if (!ok)
        {
            char log[4096]{};
            gl.GetShaderInfoLog(s,sizeof log,nullptr,log);
            throw std::runtime_error(log);
        }
        gl.AttachShader(p,s);
        gl.DeleteShader(s);
    };
    attach(GL_VERTEX_SHADER,vertex);
    attach(GL_FRAGMENT_SHADER,fragment);
    gl.LinkProgram(p);
    GLint linked=0;
    gl.GetProgramiv(p,GL_LINK_STATUS,&linked);
    require(linked!=0,"ring shader link failed");
    return p;
}

struct Frame
{
    Tick pollNs{},waitNs{},cpuNs{},publishNs{};
    Tick retiredByPoll{};
    bool timeout{},pressure{};
};

std::string measure(Context& gl, bool coherent, const std::vector<Packet>& packets, bool control=false)
{
    GLint alignment=0,maxBlock=0;
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT,&alignment);
    glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE,&maxBlock);
    require(alignment>0 && maxBlock>=static_cast<GLint>(sizeof(Packet::records)),"uniform limits");
    const auto align=std::lcm(std::size_t(alignment),sizeof(GLuint));
    const auto aligned=[align](std::size_t bytes){return (bytes+align-1)/align*align;};
    const auto stride=aligned(sizeof(Packet::records))+aligned(sizeof(Packet::commands));
    UploadRing<Context> ring(gl,stride,ringSlots,align,coherent);
    Timeline timeline(gl);

    // Allocate and poison every frame row before measuring. Read once after
    // the final fence so even a skipped command or stale frame is detectable.
    std::vector<Word4> result(width*frames,Word4{~0u,~0u,~0u,~0u});
    GLuint target=0,fbo=0,vao=0,buffers[2]{};
    gl.CreateTextures(GL_TEXTURE_2D,1,&target);
    gl.TextureStorage2D(target,1,GL_RGBA32UI,width,frames);
    gl.TextureSubImage2D(target,0,0,0,width,frames,GL_RGBA_INTEGER,GL_UNSIGNED_INT,result.data());
    gl.CreateFramebuffers(1,&fbo);
    gl.NamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,target,0);
    require(gl.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"incomplete target");
    gl.BindFramebuffer(GL_FRAMEBUFFER,fbo);
    glViewport(0,0,width,frames);
    glDisable(GL_DITHER);
    std::array<GLuint,width+1> tags{};
    for (GLuint i=0;i<=width;++i) tags[i]=(i*0xc2b2ae35u)^0x12345678u;
    const GLuint indices[]={0,0,1,2,2,1,3};
    gl.CreateBuffers(2,buffers);
    gl.NamedBufferStorage(buffers[0],sizeof tags,tags.data(),0);
    gl.NamedBufferStorage(buffers[1],sizeof indices,indices,0);
    gl.CreateVertexArrays(1,&vao);
    gl.VertexArrayElementBuffer(vao,buffers[1]);
    gl.VertexArrayVertexBuffer(vao,0,buffers[0],0,sizeof(GLuint));
    gl.VertexArrayAttribIFormat(vao,0,1,GL_UNSIGNED_INT,0);
    gl.VertexArrayAttribBinding(vao,0,0);
    gl.VertexArrayBindingDivisor(vao,0,1);
    gl.EnableVertexArrayAttrib(vao,0);
    gl.BindVertexArray(vao);
    const auto p=program(gl);
    gl.UseProgram(p);
    std::array<GLuint,2*frames> queries{};
    gl.GenQueries(static_cast<GLsizei>(queries.size()),queries.data());
    require(glGetError()==GL_NO_ERROR && !gl.errors,"GL setup failed");

    std::array<Frame,frames> timing{};
    for (GLuint f=0;f<frames;++f)
    {
        auto& t=timing[f];
        const Tick before=timeline.completed();
        const auto start=Clock::now();
        timeline.poll();
        const auto polled=Clock::now();
        t.pollNs=elapsed(start,polled);
        t.retiredByPoll=timeline.completed()-before;
        // Timeline.poll consumes ordered signalled fences, stopping at
        // the first timeout. A nonempty tail means one zero-timeout miss.
        t.timeout=timeline.completed()!=timeline.submitted();
        if (!ring.begin(timeline.completed()))
        {
            const Tick needed=ring.blockingSerial();
            require(needed==timeline.completed()+1 && needed+ringSlots==timeline.next(),"wrong fence");
            const auto blocked=Clock::now();
            timeline.wait(needed);
            t.waitNs=elapsed(blocked,Clock::now());
            t.pressure=true;
            require(ring.begin(timeline.completed()),"slot unavailable after fence");
        }
        const auto& packet=packets[f];
        const auto block=ring.push(packet.records.data(),sizeof packet.records);
        const auto indirect=ring.push(packet.commands.data(),sizeof packet.commands);
        require(block==(f%ringSlots)*stride && indirect==block+aligned(sizeof packet.records),"upload offset");
        gl.QueryCounter(queries[2*f],GL_TIMESTAMP);
        const auto publishing=Clock::now();
        if (control) ring.publish(0);
        else ring.publish();
        t.publishNs=elapsed(publishing,Clock::now());
        gl.BindBufferRange(GL_UNIFORM_BUFFER,0,ring.buffer(),static_cast<GLintptr>(block),sizeof packet.records);
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,ring.buffer());
        gl.MultiDrawElementsIndirect(GL_TRIANGLES,GL_UNSIGNED_INT,reinterpret_cast<const void*>(indirect),draws,0);
        gl.QueryCounter(queries[2*f+1],GL_TIMESTAMP);
        timeline.submit();
        ring.seal(timeline.submitted());
        t.cpuNs=elapsed(start,Clock::now());
    }

    const auto outstanding=timeline.submitted()-timeline.completed();
    const auto drainStart=Clock::now();
    timeline.wait(timeline.submitted());
    const Tick drainNs=elapsed(drainStart,Clock::now());
    require(timeline.completed()==frames,"incomplete timeline");
    std::vector<Tick> gpu,cpu,polls,waits,submit,publish;
    Tick hits=0,misses=0;
    for (GLuint i=warmup;i<frames;++i)
    {
        GLuint64 a=0,b=0;
        gl.GetQueryObjectui64v(queries[2*i],GL_QUERY_RESULT,&a);
        gl.GetQueryObjectui64v(queries[2*i+1],GL_QUERY_RESULT,&b);
        require(b>=a,"GPU clock regressed");
        gpu.push_back(b-a);
        const auto& t=timing[i];
        hits+=t.retiredByPoll;
        misses+=t.timeout;
        cpu.push_back(t.cpuNs);
        polls.push_back(t.pollNs);
        if (t.pressure) waits.push_back(t.waitNs);
        submit.push_back(t.cpuNs-t.pollNs-t.waitNs);
        publish.push_back(t.publishNs);
    }
    require(*std::max_element(gpu.begin(),gpu.end())>0,"empty timestamp interval");
    gl.GetTextureImage(target,0,GL_RGBA_INTEGER,GL_UNSIGNED_INT,
                       static_cast<GLsizei>(result.size()*sizeof(Word4)),result.data());
    Tick mismatches=0,untouched=0;
    for (GLuint frame=0;frame<frames;++frame)
    {
        for (GLuint i=0;i<draws;++i)
        {
            const auto& rec=packets[frame].records[i];
            const auto base=packets[frame].commands[i].baseInstance;
            require(base>0 && base+instances<=tags.size(),"invalid instance input");
            for (GLuint j=0;j<instances;++j)
            {
                const Word4 expected{frame,rec[1]^base,rec[2]^tags[base+j],rec[3]+j};
                const auto& actual=result[frame*width+i*instances+j];
                mismatches+=actual!=expected;
                untouched+=actual[0]==~0u;
            }
        }
    }

    gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,0);
    gl.BindBufferBase(GL_UNIFORM_BUFFER,0,0);
    require(ring.close(timeline.completed()),"invalid ring storage");
    gl.BindVertexArray(0);
    gl.UseProgram(0);
    gl.BindFramebuffer(GL_FRAMEBUFFER,0);
    gl.DeleteQueries(static_cast<GLsizei>(queries.size()),queries.data());
    gl.DeleteVertexArrays(1,&vao);
    gl.DeleteBuffers(2,buffers);
    gl.DeleteProgram(p);
    gl.DeleteFramebuffers(1,&fbo);
    glDeleteTextures(1,&target);
    require(glGetError()==GL_NO_ERROR && !gl.errors && gl.GetGraphicsResetStatus()==GL_NO_ERROR,"GL errors");
    if (control)
    {
        std::ostringstream resultJson;
        resultJson << "{\"pixels\":" << result.size() << ",\"mismatches\":" << mismatches
                   << ",\"untouched\":" << untouched << "}";
        return resultJson.str();
    }
    require(!mismatches,"indirect or UBO output mismatch");
    const auto totalWait=std::accumulate(waits.begin(),waits.end(),Tick{});
    const auto totalCpu=std::accumulate(cpu.begin(),cpu.end(),Tick{});
    std::ostringstream s;
    s << "{\"mapping\":\"" << (coherent ? "coherent" : "explicit_flush") << "\""
      << ",\"consumer_barrier\":\"" << (coherent ? "none" : "GL_UNIFORM_BARRIER_BIT") << "\""
      << ",\"slot_stride\":" << stride << ",\"validated_pixels\":" << result.size()
      << ",\"gpu_submission\":" << summary(gpu)
      << ",\"cpu_frame\":" << summary(cpu) << ",\"cpu_without_poll_and_wait\":" << summary(submit)
      << ",\"cpu_publish\":" << summary(publish)
      << ",\"cpu_poll\":" << summary(polls) << ",\"zero_timeout_calls\":" << hits+misses
      << ",\"poll_hits\":" << hits << ",\"poll_timeouts\":" << misses
      << ",\"pressure_waits\":" << waits.size() << ",\"cpu_pressure_wait\":" << summary(waits)
      << ",\"stall_fraction_of_cpu\":" << double(totalWait)/double(totalCpu)
      << ",\"drain_fences\":" << outstanding << ",\"drain_ns\":" << drainNs << "}";
    return s.str();
}
}

int main(int argc, char** argv)
{
    try
    {
        Context gl;
        const auto packets=inputs();
        const bool first=argc==2 && std::string(argv[1])=="coherent-first";
        const auto a=measure(gl,first,packets);
        const auto b=measure(gl,!first,packets);
        const auto control=measure(gl,false,packets,true);
        std::cout << "{\"spdx\":\"GPL-3.0-or-later\",\"device\":"
            << std::quoted(reinterpret_cast<const char*>(glGetString(GL_RENDERER)))
            << ",\"gl\":" << std::quoted(reinterpret_cast<const char*>(glGetString(GL_VERSION)))
            << ",\"slots\":" << ringSlots << ",\"frames_per_mode\":" << frames
            << ",\"warmup\":" << warmup << ",\"measured_per_mode\":" << frames-warmup
            << ",\"indexed_commands_per_frame\":" << draws << ",\"instances_per_command\":" << instances
            << ",\"ubo_bytes_per_frame\":" << sizeof(Packet::records)
            << ",\"indirect_bytes_per_frame\":" << sizeof(Packet::commands)
            << ",\"scope\":\"One MDI per synthetic frame. GPU timestamps bracket publication, binding and all draws. CPU frame includes polling, bounded pressure waits, copies, publication, submission, fence and flush. Final drain, validation and input generation excluded.\""
            << ",\"accounting\":\"Polling times include signalled fence deletion. Stall counts only explicit pressure waits. Implicit driver waits remain in CPU frame. Output checks include warmup.\""
            << ",\"flush_only_control\":" << control
            << ",\"modes\":[" << a << "," << b << "]}\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "Upload benchmark failed: " << e.what() << '\n';
        return 1;
    }
}
