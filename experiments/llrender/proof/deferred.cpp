// SPDX-License-Identifier: GPL-3.0-or-later
// Private oracle adapter. Candidate and subject each consume the identical
// byte stream from deferred_test.py through the same single-context backend.
#include "../gl46/context_win32.h"
#include "../gl46/device.h"
#include <fstream>
#include <chrono>
#include <cmath>
#include <sstream>

using namespace render;
using namespace render::gl46;
using Block=std::array<std::array<float,4>,46>;
static_assert(sizeof(Block)==46*16);
constexpr const char* maps[]={"diffuseRect","specularRect","normalMap","depthMap","lightFunc","projectionMap","lightMap"};
constexpr const char* kinds[]={"point","spot","multi1","multispot"};

static void ensure(bool ok,const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

static std::string source(const std::string& name)
{
    std::ifstream in(name);
    ensure(bool(in),name.c_str());
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

static void validateInterface(Api& g, GLuint program)
{
    GLint blocks=0,count=0;
    g.GetProgramiv(program,GL_ACTIVE_UNIFORM_BLOCKS,&blocks);
    ensure(blocks==1,"uniform block count");
    const GLenum props[]={GL_BUFFER_BINDING,GL_BUFFER_DATA_SIZE};
    GLint vals[2]{};
    g.GetProgramResourceiv(program,GL_UNIFORM_BLOCK,0,2,props,2,nullptr,vals);
    ensure(vals[0]==7 && vals[1]==sizeof(Block),"uniform block layout");

    g.GetProgramiv(program,GL_ACTIVE_UNIFORMS,&count);
    unsigned mask=0;
    for (GLint i=0;i<count;++i)
    {
        char name[256]{};
        GLint size;
        GLenum type;
        g.GetActiveUniform(program,i,sizeof name,nullptr,&size,&type,name);
        const auto location=g.GetUniformLocation(program,name);
        if (location<0) continue;
        ensure(type==GL_SAMPLER_2D && size==1,"unexpected descriptor");
        GLint unit=-1;
        g.GetUniformiv(program,location,&unit);
        ensure(unit>=0 && unit<7 && !(mask & (1u<<unit)),"aliased sampler binding");
        mask|=1u<<unit;
    }
    ensure(mask==127,"incomplete sampled resources");
}

static void bindSubject(Api& g,GLuint id,const Block& b)
{
    auto loc=[&](const char* name){return g.GetUniformLocation(id,name);};
    for (GLint i=0;i<7;++i) g.ProgramUniform1i(id,loc(maps[i]),i);
    g.ProgramUniformMatrix4fv(id,loc("inv_proj"),1,GL_TRUE,b[0].data());
    g.ProgramUniformMatrix4fv(id,loc("proj_mat"),1,GL_TRUE,b[4].data());
    const auto lights=static_cast<int>(b[45][1]);
    g.ProgramUniform4fv(id,loc("light[0]"),lights,b[8].data());
    g.ProgramUniform4fv(id,loc("light_col[0]"),lights,b[24].data());
    g.ProgramUniform1i(id,loc("light_count"),lights);
    g.ProgramUniform3fv(id,loc("center"),1,b[8].data());
    g.ProgramUniform3fv(id,loc("color"),1,b[24].data());
    g.ProgramUniform1f(id,loc("size"),b[8][3]);
    g.ProgramUniform1f(id,loc("falloff"),b[24][3]);
    g.ProgramUniform3fv(id,loc("proj_origin"),1,b[40].data());
    g.ProgramUniform3fv(id,loc("proj_n"),1,b[41].data());
    g.ProgramUniform3fv(id,loc("proj_p"),1,b[42].data());
    g.ProgramUniform1f(id,loc("proj_lod"),b[41][3]);
    g.ProgramUniform1f(id,loc("proj_focus"),b[42][3]);
    g.ProgramUniform1i(id,loc("proj_shadow_idx"),static_cast<int>(b[43][0]));
    g.ProgramUniform1f(id,loc("shadow_fade"),b[43][1]);
    g.ProgramUniform1f(id,loc("proj_range"),b[43][2]);
    g.ProgramUniform1f(id,loc("proj_ambiance"),b[43][3]);
    g.ProgramUniform1i(id,loc("classic_mode"),static_cast<int>(b[44][0]));
    g.ProgramUniform2fv(id,loc("screen_res"),1,&b[44][1]);
    g.ProgramUniform1f(id,loc("far_z"),b[44][3]);
}

static void run(bool oracle,bool coherent,bool accumulate)
{
    std::ifstream input("lights.bin",std::ios::binary);
    input.exceptions(std::ios::failbit|std::ios::badbit);
    std::ofstream output("linear.bin",std::ios::binary);
    output.exceptions(std::ios::failbit|std::ios::badbit);
    unsigned w,h,count;
    const auto read=[&](void* data,std::size_t n){input.read(static_cast<char*>(data),n);};
    read(&w,4); read(&h,4); read(&count,4);
    ensure(w && h && w<=256 && h<=256 && count && count<=2048,"invalid pass extent");
    const unsigned pixels=w*h;
    Context ctx;
    std::cout << glGetString(GL_RENDERER) << '\n' << glGetString(GL_VERSION) << '\n';
    Device device(ctx,128ull<<20,8u<<20,coherent);
    std::array<Handle,19> programs;
    const auto vertex=source(oracle ? "oracle.vert":"deferred.vert");
    for (std::size_t i=0;i<programs.size();++i)
    {
        if (i && !oracle) { programs[i]=programs[0]; continue; }
        const std::string kind=i<4 ? kinds[i] : "multi"+std::to_string(i-2);
        const auto fragment=source(oracle ? "oracle-"+kind+".frag":"deferred.frag");
        programs[i]=device.program(vertex,fragment,[&](GLuint id){
            if (!oracle) validateInterface(ctx,id);
            else for (auto name : {"diffuseRect","specularRect","depthMap","normalMap","lightFunc","inv_proj"})
                ensure(ctx.GetUniformLocation(id,name)>=0,"subject interface");
        });
    }
    const auto target=device.image({w,h,Format::rgba32f,true});
    std::array<Handle,7> textures;
    std::array<std::vector<float>,7> images;
    std::array<Upload,7> uploads;
    for (unsigned j=0;j<7;++j)
    {
        textures[j]=device.image({w,h,Format::rgba32f,false,j==5});
        images[j].resize(pixels*4);
        uploads[j]={textures[j],images[j]};
    }
    std::deque<Readback> pending;
    std::vector<float> result(pixels*4);
    auto drain=[&]{
        const auto ticket=pending.front();
        if (!device.consume(ticket,result))
        {
            device.wait(ticket.completion);
            ensure(device.consume(ticket,result),"receipt did not complete");
        }
        output.write(reinterpret_cast<const char*>(result.data()),pixels*16);
        pending.pop_front();
    };
    using Clock=std::chrono::steady_clock;
    const auto ns=[](Clock::duration d){return std::chrono::duration_cast<std::chrono::nanoseconds>(d).count();};
    std::vector<GLuint> queries(count*2);
    ctx.GenQueries(static_cast<GLsizei>(queries.size()),queries.data());
    std::vector<long long> cpu(count);
    for (unsigned j=0;j<count;++j)
    {
        Block block;
        read(&block,sizeof block);
        const auto mode=block[45][0], lights=block[45][1];
        ensure(mode>=0 && mode<4 && mode==std::floor(mode) && lights>=1 && lights<=16 &&
               lights==std::floor(lights) && (mode==2 || lights==1),"unknown subject");
        const auto kind=static_cast<unsigned>(mode==2 && lights>1 ? 2+lights : mode);
        if (!accumulate || !j)
            for (auto& values : images) read(values.data(),pixels*16);
        if (j%2)
        {
            glColorMask(0,0,0,0);
            glEnable(GL_SCISSOR_TEST); glScissor(0,0,0,0);
            glEnable(GL_BLEND); glEnable(GL_RASTERIZER_DISCARD);
            glBlendFunc(GL_ZERO,GL_ZERO);
            ctx.BlendEquation(GL_FUNC_REVERSE_SUBTRACT);
            glPixelStorei(GL_UNPACK_SKIP_PIXELS,7);
            glPixelStorei(GL_PACK_SWAP_BYTES,1);
        }
        const auto start=Clock::now();
        ColorOutput color{accumulate && j>0};
        if (!accumulate) color.clear.fill(-1.f); // distinguish discard from black
        const bool pack=!accumulate || j==count-1;
        const auto batch=std::span<const Upload>(uploads).first(!accumulate || !j ? uploads.size() : 0);
        const auto ticket=device.draw(programs[kind],target,textures,batch,
            std::as_bytes(std::span(block)),pack,[&](GLuint id){if (oracle) bindSubject(ctx,id,block);},7,
            {queries[j*2],queries[j*2+1]},color);
        if (pack) pending.push_back(ticket);
        cpu[j]=ns(Clock::now()-start);
        if (pending.size()>=3) drain();
    }
    for (auto texture : textures) device.retire(texture);
    device.retire(target);
    for (unsigned i=0;i<(oracle ? programs.size() : 1u);++i) device.retire(programs[i]);
    while (!pending.empty()) drain();
    std::ofstream timing("timing.csv");
    timing.exceptions(std::ios::failbit|std::ios::badbit);
    timing << "submit_ns,draw_ns\n";
    for (unsigned j=0;j<count;++j)
    {
        GLuint64 start,end;
        ctx.GetQueryObjectui64v(queries[j*2],GL_QUERY_RESULT,&start);
        ctx.GetQueryObjectui64v(queries[j*2+1],GL_QUERY_RESULT,&end);
        ensure(end>=start,"timestamp inversion");
        timing << cpu[j] << ',' << end-start << '\n';
    }
    ctx.DeleteQueries(static_cast<GLsizei>(queries.size()),queries.data());
    auto s=device.counters();
    ensure(s.committed==3*(8u<<20) && s.retirements==(accumulate ? 1u : count)+8+(oracle ? 19 : 1),"retirement leak");
    ensure(!ctx.errors && glGetError()==GL_NO_ERROR,"GL diagnostics");
    std::cout << s.uploads << ' ' << s.raw << ' ' << s.war << ' ' << s.waw << ' ' << s.transitions
              << ' ' << s.crossFrame << ' ' << s.retirements << ' ' << s.highWater << ' ' << s.waits << '\n';
    device.close();
    device.close();
}

int main(int argc,char** argv)
{
    try
    {
        ensure(argc==3 || (argc==4 && std::string(argv[3])=="accumulate"),"invalid pass arguments");
        ensure(std::string(argv[1])=="oracle" || std::string(argv[1])=="candidate","program");
        ensure(std::string(argv[2])=="coherent" || std::string(argv[2])=="flush","mapping");
        run(std::string(argv[1])=="oracle",std::string(argv[2])=="coherent",argc==4);
        return 0;
    }
    catch (const std::exception& e) {std::cerr << e.what() << '\n'; return 1;}
}
