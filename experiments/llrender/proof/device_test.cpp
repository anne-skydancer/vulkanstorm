// SPDX-License-Identifier: GPL-3.0-or-later
// Native device contract tests. Real offscreen 4.6 context, no viewer assets.
#include "../gl46/context_win32.h"
#include "../gl46/device.h"
#include <cmath>
#include <exception>
#include <iostream>

namespace
{
using namespace render;
using namespace render::gl46;
using Pixel = std::array<float,4>;

constexpr const char* vertex = R"(#version 460 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p*2.-1.,0.,1.);
})";

std::string fragment(GLuint binding)
{
    return "#version 460 core\nlayout(std140,binding=" + std::to_string(binding) + R"() uniform Params {
    vec4 gain;
};
layout(binding=0) uniform sampler2D sourceMap;
layout(location=0) out vec4 result;
void main() {
    result = texelFetch(sourceMap,ivec2(0),0)*gain;
})";
}

void verify(bool ok, const char* expression, int line)
{
    if (!ok) throw std::runtime_error(std::string(expression)+" at line "+std::to_string(line));
}
#define check(test) verify((test),#test,__LINE__)

template<class Error=std::logic_error, class F>
void rejects(const char* label, F action)
{
    try { action(); }
    catch (const Error&) { return; }
    catch (const std::exception& e) { throw std::runtime_error(std::string(label)+": "+e.what()); }
    throw std::runtime_error(std::string("accepted ")+label);
}

auto validate(Api& gl, GLint expected)
{
    return [&gl,expected](GLuint id) {
        const GLuint index=gl.GetProgramResourceIndex(id,GL_UNIFORM_BLOCK,"Params");
        check(index!=GL_INVALID_INDEX);
        const GLenum properties[]={GL_BUFFER_BINDING,GL_BUFFER_DATA_SIZE};
        GLint values[2]{};
        gl.GetProgramResourceiv(id,GL_UNIFORM_BLOCK,index,2,properties,2,nullptr,values);
        if (values[0]!=expected || values[1]!=sizeof(Pixel))
            throw std::invalid_argument("mismatched uniform ABI");
    };
}

constexpr Pixel source{.25f,.5f,.75f,1.f};
constexpr Pixel gain{.5f,.25f,1.f,1.f};
constexpr Pixel colour{.125f,.125f,.75f,1.f};

void read(Device& device,Readback ticket,std::size_t pixels,Pixel expected)
{
    std::vector<float> output(4*pixels,-42.f);
    if (!device.consume(ticket,output))
    {
        device.wait(ticket.completion);
        check(device.consume(ticket,output));
    }
    for (std::size_t i=0;i<output.size();++i)
        check(std::isfinite(output[i]) && output[i]==expected[i%4]);
    rejects("already consumed buffer",[&]{device.consume(ticket,output);});
}

void limits(Context& gl, bool coherent, std::size_t slot)
{
    const auto ring=3*slot;
    rejects("short upload budget",[&]{Device invalid(gl,ring-1,slot,coherent);});
    rejects("misaligned upload slot",[&]{Device invalid(gl,ring,slot-1,coherent);});
    // Exactly enough for the ring, the source texel, one 2x2 target and its pack.
    const auto budget=ring+16+64+64;
    Device d(gl,budget,slot,coherent);
    const auto program=d.program(vertex,fragment(0),validate(gl,0));
    const auto tex=d.image({1,1,Format::rgba32f});
    const auto dst=d.image({2,2,Format::rgba32f,true});
    const auto spare=d.image({2,2,Format::rgba32f});
    check(d.counters().committed==budget);
    const std::array images{tex};
    const std::array input{Upload{tex,source}};
    const auto constants=std::as_bytes(std::span(gain));
    rejects<std::length_error>("excessive allocation",[&]{d.image({1,1,Format::rgba8});});
    rejects<std::length_error>("unbudgeted pack",[&]{d.draw(program,dst,images,input,constants,true);});
    check(d.counters().uploads==0 && d.counters().highWater==budget);
    d.retire(spare);
    auto ticket=d.draw(program,dst,images,input,constants,true);
    d.retire(dst);
    // Retiring a handle does not refund its bytes before timeline progress.
    check(d.completed()<ticket.completion.serial && d.counters().committed==budget);
    rejects<std::length_error>("premature budget reuse",[&]{d.image({2,2,Format::rgba32f,true});});
    d.wait(ticket.completion);
    const auto replacement=d.image({4,1,Format::rgba32f,true});
    check(replacement!=dst && d.counters().committed==budget);
    read(d,ticket,4,colour);
    read(d,d.draw(program,replacement,images,{},constants,true),4,colour);
    check(d.counters().highWater==budget);
    d.close();
}

void ownerTests(Device& d)
{
    std::exception_ptr error;
    std::thread worker([&]{
        try
        {
            rejects("non-owner poll",[&]{d.poll();});
            rejects("non-owner creation",[&]{d.image({1,1,Format::rgba8});});
            rejects("non-owner shutdown",[&]{d.close();});
        }
        catch (...) { error=std::current_exception(); }
    });
    worker.join();
    if (error) std::rethrow_exception(error);
    {
        Context other;
        rejects("wrong current context",[&]{d.poll();});
        check(other.errors==0);
    }
    d.poll();
}

void run(bool coherent)
{
    Context gl;
    GLint alignment=0, units=0, maxBlock=0, bindings=0;
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT,&alignment);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS,&units);
    glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE,&maxBlock);
    glGetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS,&bindings);
    check(alignment>0 && units>=8 && maxBlock>=256 && bindings>=2);
    const auto slot=std::lcm(std::size_t(alignment),std::size_t(1024));
    const auto budget=slot*16;
    limits(gl,coherent,slot);
    Device d(gl,budget,slot,coherent);
    ownerTests(d);
    const auto pipeline=d.program(vertex,fragment(0),validate(gl,0));
    const auto target=d.image({3,2,Format::rgba32f,true});
    const auto tex=d.image({1,1,Format::rgba32f});
    const auto z=d.image({1,1,Format::depth32f,true});
    const std::array images{tex};
    const std::array upload{Upload{tex,source}};
    const auto constants=std::as_bytes(std::span(gain));
    rejects("zero extent",[&]{d.image({0,1,Format::rgba8});});
    rejects("unknown format",[&]{d.image({1,1,static_cast<Format>(99)});});
    rejects("missing FBO",[&]{d.draw(pipeline,tex,{},upload,constants,false);});
      rejects("uninitialized blend",[&]{d.draw(pipeline,target,images,upload,constants,false,{},0,{},{true});});
    rejects("depth output",[&]{d.draw(pipeline,z,images,upload,constants,false);});
    rejects("wrong pipeline type",[&]{d.draw(tex,target,images,upload,constants,false);});
    rejects("wrong input type",[&]{d.draw(pipeline,target,std::array{pipeline},{},constants,false);});
    rejects("empty uniforms",[&]{d.draw(pipeline,target,images,upload,{},false);});
    const std::vector<std::byte> large(std::size_t(maxBlock)+1);
    rejects("too many uniforms",[&]{d.draw(pipeline,target,images,upload,large,false);});
    const std::vector<Handle> many(std::size_t(units)+1,tex);
    rejects("excessive texture units",[&]{d.draw(pipeline,target,many,upload,constants,false);});
    rejects("duplicate upload",[&]{
        d.draw(pipeline,target,images,std::array{upload[0],upload[0]},constants,false);
    });
    rejects("short upload",[&]{
        d.draw(pipeline,target,images,std::array{Upload{tex,std::span(source).first(3)}},constants,false);
    });
    rejects("attachment feedback",[&]{d.draw(pipeline,target,std::array{target},{},constants,false);});
    const std::array<float,24> contents{};
    rejects("upload to target",[&]{
        d.draw(pipeline,target,images,std::array{Upload{target,contents}},constants,false);
    });
    rejects("uninitialized input",[&]{d.draw(pipeline,target,images,{},constants,false);});

    // An exactly full pixel stream leaves no room for uniforms. The failed
    // batch must release the writing slot and leave the texture uninitialized.
    const auto big=d.image({static_cast<unsigned>(slot/16),1,Format::rgba32f});
    const std::vector<float> data(slot/sizeof(float),.5f);
    rejects<std::length_error>("upload slot overflow",[&]{
        d.draw(pipeline,target,std::array{big},std::array{Upload{big,data}},constants,false);
    });
    rejects("aborted upload published",[&]{d.draw(pipeline,target,std::array{big},{},constants,false);});
    d.retire(big);
    check(d.counters().uploads==0 && d.completed()==0);

    // Actual uploads and uniforms must override hostile inherited GL state.
    glEnable(GL_SCISSOR_TEST);
    glScissor(0,0,0,0);
    glEnable(GL_RASTERIZER_DISCARD);
    glColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
    glPixelStorei(GL_PACK_SKIP_PIXELS,11);
    glPixelStorei(GL_UNPACK_SKIP_ROWS,7);
    const auto first=d.draw(pipeline,target,images,upload,constants,true);
    check(first.completion.serial==1 && first.buffer.epoch==pipeline.epoch);
    rejects("null receipt",[&]{d.wait({});});
    rejects("zero serial",[&]{d.wait({pipeline.epoch,0});});
    rejects("future receipt",[&]{d.wait({pipeline.epoch,2});});
    std::array<float,24> output{};
    rejects("short destination",[&]{d.consume(first,std::span(output).first(23));});
    rejects("texture used as pack",[&]{d.consume({first.completion,tex},output);});

    // A linked shader with an incompatible reflected slot never replaces
    // the old handle or invalidates its outstanding receipt.
    rejects<std::invalid_argument>("mismatched reload",[&]{
        d.program(vertex,fragment(1),validate(gl,0));
    });
    const auto second=d.draw(pipeline,target,images,{},constants,true);
    check(second.completion.serial==2);
    rejects("wrong pack receipt",[&]{d.consume({second.completion,first.buffer},output);});
    {
        Device other(gl,budget,slot,coherent);
        const auto alien=other.image({1,1,Format::rgba32f});
        check(alien.epoch!=pipeline.epoch && alien.id==pipeline.id);
        rejects("foreign sample",[&]{d.draw(pipeline,target,std::array{alien},{},constants,false);});
        rejects("foreign receipt",[&]{other.wait(first.completion);});
        rejects("foreign pack",[&]{other.consume(first,output);});
        rejects("foreign completion epoch",[&]{d.consume({{alien.epoch,1},first.buffer},output);});
        rejects("foreign retirement",[&]{d.retire(alien);});
    }
    const auto resized=d.image({2,4,Format::rgba32f,true});
    // Rejected draws above may already have polled earlier fences. Submit
    // one more use immediately before retirement so it is still pending.
    const auto latest=d.draw(pipeline,target,images,{},constants,false);
    const auto committed=d.counters().committed;
    d.retire(target);
    check(d.counters().committed==committed);
    rejects("double retirement",[&]{d.retire(target);});
    rejects("retired target",[&]{d.draw(pipeline,target,images,{},constants,false);});
    d.wait(latest.completion);
    read(d,second,6,colour);
    read(d,first,6,colour);
    check(d.counters().committed==committed-3*6*sizeof(Pixel));
    // Exercise at least two complete turns of the three-slot ring, varying
    // both pixel and constant data. Consume in reverse submission order.
    std::array<Readback,8> tickets;
    std::array<Pixel,8> expected;
    for (std::size_t i=0;i<tickets.size();++i)
    {
        const float k=static_cast<float>(i+1)/8.f;
        Pixel pixels{k,1.f,.25f,1.f};
        Pixel scale{.5f,k,.5f,1.f};
        expected[i]={k*.5f,k,.125f,1.f};
        tickets[i]=d.draw(pipeline,resized,images,std::array{Upload{tex,pixels}},
                          std::as_bytes(std::span(scale)),true);
        pixels.fill(-1.f);
        scale.fill(-1.f);
    }
    d.wait(tickets.back().completion);
    for (std::size_t i=tickets.size();i>0;--i)
        read(d,tickets[i-1],8,expected[i-1]);
    const auto& c=d.counters();
    check(c.crossFrame && c.raw && c.war && c.waw && c.transitions);
    check(c.uploads==9 && c.bytes==9*sizeof(Pixel) && c.highWater<=budget);

    const auto alternate=d.program(vertex,fragment(1),validate(gl,1));
    read(d,d.draw(alternate,resized,images,upload,constants,true,{},1),8,colour);
    d.retire(pipeline);
    rejects("stale pipeline",[&]{d.draw(pipeline,resized,images,{},constants,false);});
    const auto noPack=d.draw(alternate,resized,images,{},constants,false,{},1);
    check(noPack.buffer==Handle{});
    rejects("no readback requested",[&]{d.consume(noPack,output);});
    const auto pending=d.draw(alternate,resized,images,{},constants,true,{},1);
    d.retire(tex);
    d.retire(resized);
    d.retire(alternate);
    d.close(); // Must finish the pending writes and free the unread pack.
    d.close();
    rejects("closed device",[&]{d.poll();});
    rejects("closed readback",[&]{d.consume(pending,output);});

    Device again(gl,budget,slot,coherent);
    const auto fresh=again.program(vertex,fragment(0),validate(gl,0));
    const auto newTarget=again.image({1,1,Format::rgba32f,true});
    const auto newTexture=again.image({1,1,Format::rgba32f});
    check(fresh.epoch!=pipeline.epoch && fresh.id==pipeline.id && newTexture.id==tex.id);
    rejects("previous epoch source",[&]{again.draw(fresh,newTarget,images,upload,constants,false);});
    rejects("previous epoch program",[&]{again.draw(pipeline,newTarget,{}, {}, constants,false);});
    auto ticket=again.draw(fresh,newTarget,std::array{newTexture},std::array{Upload{newTexture,source}},
                           constants,true);
    check(ticket.completion.serial==first.completion.serial);
    rejects("recycled receipt",[&]{again.wait(first.completion);});
    read(again,ticket,1,colour);
    check(gl.errors==0 && glGetError()==GL_NO_ERROR);
    std::cout << (coherent ? "Coherent" : "Explicit flush") << " mapping and epoch tests passed.\n";

    // Reject invalid binding numbers before any publication or GL calls.
    rejects("uniform binding beyond device limit",[&]{
        again.draw(fresh,newTarget,std::array{newTexture},{},constants,false,{},static_cast<GLuint>(bindings));
    });
    read(again,again.draw(fresh,newTarget,std::array{newTexture},{},constants,true),1,colour);
    again.close();
    check(gl.errors==0 && glGetError()==GL_NO_ERROR);
}
}

static GLenum APIENTRY resetForTest() { return GL_UNKNOWN_CONTEXT_RESET; }

static unsigned pollCalls;
static GLenum APIENTRY pendingForTest(GLsync, GLbitfield flags, GLuint64 timeout)
{
    check(flags==0 && timeout==0);
    ++pollCalls;
    return GL_TIMEOUT_EXPIRED;
}

static void resetTest()
{
    using namespace render;
    using namespace render::gl46;
    Handle previous;
    {
        Context context;
        std::cout << "WGL reset notification " << context.resetNotification << '\n';
        Device device(context,1<<20,16384,true);
        previous=device.image({1,1,Format::rgba32f,true});
        const auto tex=device.image({1,1,Format::rgba32f});
        const auto prog=device.program(vertex,fragment(0),validate(context,0));
        auto ticket=device.draw(prog,previous,std::array{tex},std::array{Upload{tex,source}},
                                std::as_bytes(std::span(gain)),true);
        const auto wait=context.ClientWaitSync;
        context.ClientWaitSync=pendingForTest;
        Pixel result{};
        check(!device.consume(ticket,result) && pollCalls==1 && device.completed()==0);
        context.ClientWaitSync=wait;
        context.GetGraphicsResetStatus=resetForTest;
        rejects<std::runtime_error>("failed to detect reset",[&]{device.poll();});
        rejects("lost receipt",[&]{device.wait(ticket.completion);});
        rejects("lost allocation",[&]{device.retire(previous);});
        device.close();
    }
    Context next(false,false);
    Device device(next,1<<20,16384,false);
    const auto fresh=device.image({1,1,Format::rgba32f,true});
    check(fresh.epoch!=previous.epoch);
    rejects("old context",[&]{device.retire(previous);});
    device.close();
    std::cout << "PASS injected reset with outstanding pack and new non-debug context.\n";
}

int main()
{
    int failures=0;
    for (bool coherent : {false,true})
    {
        try { run(coherent); }
        catch (const std::exception& e)
        {
            std::cerr << "Device test failed (" << (coherent ? "coherent" : "explicit flush")
                      << "): " << e.what() << '\n';
            ++failures;
        }
    }
    if (failures) return 1;
    try { resetTest(); }
    catch (const std::exception& e) {std::cerr << e.what() << '\n'; return 1;}
    std::cout << "PASS. GL 4.6 device lifecycle and submission controls.\n";
    return 0;
}
