// SPDX-License-Identifier: GPL-3.0-or-later
#include "gl_plan.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <numeric>

using U = std::uint32_t;
using Vec = std::array<float,4>;
using Record = std::array<U,4>;
struct Query { Vec position; Record expected; };
struct Command { U count, instances, first; std::int32_t base; U page; };
static_assert(sizeof(Command)==20 && offsetof(Command,base)==12 && sizeof(Query)==32);

template<class T>
std::vector<T> load(const char* path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    require(bool(in), path);
    auto bytes = static_cast<std::size_t>(in.tellg());
    require(bytes && bytes < 32*1024*1024 && bytes % sizeof(T) == 0,"fixture length");
    std::vector<T> v(bytes/sizeof(T));
    in.seekg(0);
    require(bool(in.read(reinterpret_cast<char*>(v.data()), bytes)), path);
    return v;
}
template<class T>
void save(const char* path, const std::vector<T>& data) {
    std::ofstream out(path,std::ios::binary);
    require(bool(out.write(reinterpret_cast<const char*>(data.data()), data.size()*sizeof(T))), path);
}

int main() try {
    constexpr U pages=30, side=64, quads=12;
    const auto vertices = load<Vec>("vertices.bin");
    const auto table = load<Record>("pages.bin");
    const auto layers = load<U>("layers.bin");
    const auto queries = load<Query>("queries.bin");
    require(vertices.size()==4*quads && table.size()==pages && layers.size()==pages,"input shape");
    Device d;
    auto build = d.link({{GL_COMPUTE_SHADER,"prepare.glsl"}});
    auto depth = d.link({{GL_VERTEX_SHADER,"caster.glsl"},{GL_FRAGMENT_SHADER,"cutout.glsl"}});
    auto lookup = d.link({{GL_COMPUTE_SHADER,"resolve.glsl"}});

    std::array<GLuint,7> b{};
    d.CreateBuffers(GLsizei(b.size()),b.data());
    std::array<U,pages> pageIDs{};
    std::iota(pageIDs.begin(),pageIDs.end(),0u);
    const U indices[]={0,1,2,2,3,0};
    std::vector<Command> cmds(pages*quads);
    std::vector<Record> hits(queries.size());
    d.NamedBufferStorage(b[0],vertices.size()*sizeof(Vec),vertices.data(),0);
    d.NamedBufferStorage(b[1],cmds.size()*sizeof(Command),nullptr,0);
    d.NamedBufferStorage(b[2],table.size()*sizeof(Record),table.data(),0);
    d.NamedBufferStorage(b[3],sizeof(indices),indices,0);
    d.NamedBufferStorage(b[4],queries.size()*sizeof(Query),queries.data(),0);
    d.NamedBufferStorage(b[5],hits.size()*sizeof(Record),nullptr,0);
    d.NamedBufferStorage(b[6],sizeof(pageIDs),pageIDs.data(),0);
    for (U i : {0,1,2,4,5}) d.BindBufferBase(GL_SHADER_STORAGE_BUFFER,i,b[i]);
    d.BindBuffer(GL_DRAW_INDIRECT_BUFFER,b[1]);

    GLuint vao, pool, fb;
    d.CreateVertexArrays(1,&vao);
    d.VertexArrayElementBuffer(vao,b[3]);
    d.VertexArrayVertexBuffer(vao,0,b[0],0,sizeof(Vec));
    d.VertexArrayVertexBuffer(vao,1,b[6],0,sizeof(U));
    d.VertexArrayAttribFormat(vao,0,4,GL_FLOAT,GL_FALSE,0);
    d.VertexArrayAttribIFormat(vao,1,1,GL_UNSIGNED_INT,0);
    for(U i : {0,1}) {
        d.VertexArrayAttribBinding(vao,i,i);
        d.EnableVertexArrayAttrib(vao,i);
    }
    d.VertexArrayBindingDivisor(vao,1,1);
    d.BindVertexArray(vao);
    d.CreateTextures(GL_TEXTURE_2D_ARRAY,1,&pool);
    d.TextureStorage3D(pool,1,GL_DEPTH_COMPONENT32F,side,side,pages);
    d.TextureParameteri(pool,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    d.TextureParameteri(pool,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    d.TextureParameteri(pool,GL_TEXTURE_COMPARE_MODE,GL_NONE);
    d.CreateFramebuffers(1,&fb);
    d.NamedFramebufferDrawBuffer(fb,GL_NONE);
    d.NamedFramebufferReadBuffer(fb,GL_NONE);
    for (auto layer : layers) {
        require(layer < pages,"physical layer");
        d.NamedFramebufferTextureLayer(fb,GL_DEPTH_ATTACHMENT,pool,0,layer);
        require(d.CheckNamedFramebufferStatus(fb,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"incomplete depth");
    }
    d.ClipControl(GL_LOWER_LEFT,GL_ZERO_TO_ONE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glClearDepth(0.0);
    glViewport(0,0,side,side);

    auto raster = [&](bool multi) {
        d.BindTextureUnit(3,0);
        d.UseProgram(depth);
        d.BindFramebuffer(GL_FRAMEBUFFER,fb);
        for (U page=0;page<pages;++page) {
            d.NamedFramebufferTextureLayer(fb,GL_DEPTH_ATTACHMENT,pool,0,layers[page]);
            glClear(GL_DEPTH_BUFFER_BIT);
            const auto offset=std::size_t(page)*quads*sizeof(Command);
            if (multi) {
                d.MultiDrawElementsIndirect(GL_TRIANGLES,GL_UNSIGNED_INT,reinterpret_cast<const void*>(offset),
                                            quads,sizeof(Command));
            } else {
                for(U q=0;q<quads;++q)
                    d.DrawElementsIndirect(GL_TRIANGLES,GL_UNSIGNED_INT,
                                           reinterpret_cast<const void*>(offset+q*sizeof(Command)));
            }
        }
        d.BindFramebuffer(GL_FRAMEBUFFER,0);
    };

    // Compile once for each requested output. No graph traversal or names in the draw loop.
    using point::Op;
    const auto benchmark = point::lower(point::select("resolve"));
    const auto justDepth = point::lower(point::select("readDepth"));
    const auto capture = point::lower(point::select("readAll"));
    require(benchmark.size()==3 && benchmark[0].op==Op::prepare && benchmark[1].op==Op::raster &&
            benchmark[2].op==Op::resolve, "incompatible timing plan");
    require(capture.size()==4 && capture[1].before==GL_COMMAND_BARRIER_BIT &&
            !capture[2].before && capture.back().before==GL_BUFFER_UPDATE_BARRIER_BIT,
            "unexpected GL barrier plan");
    std::vector<float> z(side*side*pages);
    constexpr int warmup=12, pairs=96, samples=2*pairs;
    std::array<GLuint,4*samples> timestamps{};
    d.GenQueries(GLsizei(timestamps.size()),timestamps.data());
    std::array<double,samples> submit{};
    using Clock = std::chrono::steady_clock;
    auto batched = [](int k) { return ((k / 2) & 1) == (k & 1); };
    auto execute = [&](const auto& plan, int k, bool multi) {
        int pos = 0;
        auto stamp = [&]() {
            if (k>=0) d.QueryCounter(timestamps[4*k+pos++],GL_TIMESTAMP);
        };
        auto start=Clock::now();
        stamp();
        // Cross-trial reuse belongs to the caller, outside the single-frame graph.
        d.MemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        for (auto step : plan) {
            if (step.before) d.MemoryBarrier(step.before);
            switch (step.op) {
            case Op::prepare:
                d.UseProgram(build);
                d.DispatchCompute((pages*quads+31)/32,1,1);
                break;
            case Op::raster:
                raster(multi);
                break;
            case Op::resolve:
                d.UseProgram(lookup);
                d.BindTextureUnit(3,pool);
                d.DispatchCompute(GLuint((queries.size()+31)/32),1,1);
                break;
            case Op::readAll:
            case Op::readDepth:
                d.wait();
                d.GetTextureImage(pool,0,GL_DEPTH_COMPONENT,GL_FLOAT,GLsizei(z.size()*sizeof(float)),z.data());
                if (step.op==Op::readAll) {
                    d.GetNamedBufferSubData(b[1],0,cmds.size()*sizeof(Command),cmds.data());
                    d.GetNamedBufferSubData(b[5],0,hits.size()*sizeof(Record),hits.data());
                }
                break;
            }
            stamp();
        }
        if(k>=0) submit[k]=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
    };
    execute(justDepth,-1,true);
    save("depth-only.bin",z);
    for (int k=0;k<2*warmup;++k) execute(benchmark,-1,batched(k));
    d.wait();
    for (int k=0;k<samples;++k) execute(benchmark,k,batched(k));
    d.wait();
    std::ofstream timing("times.csv");
    timing << "pair,mode,submit_us,prepare_us,depth_us,resolve_us,total_gpu_us\n";
    for (int i=0;i<samples;++i) {
        GLuint64 t[4]{};
        for(int p=0;p<4;++p) d.GetQueryObjectui64v(timestamps[i*4+p],GL_QUERY_RESULT,&t[p]);
        require(t[0]<=t[1] && t[1]<=t[2] && t[2]<=t[3],"timestamps");
        timing << i/2 << ',' << (batched(i) ? "multi" : "single") << ',' << submit[i] << ','
               << (t[1]-t[0])/1000. << ',' << (t[2]-t[1])/1000. << ','
               << (t[3]-t[2])/1000. << ',' << (t[3]-t[0])/1000. << '\n';
    }
    for(bool multi : {false,true}) {
        execute(capture,-1,multi);
        save(multi ? "commands.bin" : "single-commands.bin",cmds);
        save(multi ? "depth.bin" : "single-depth.bin",z);
        save(multi ? "hits.bin" : "single-hits.bin",hits);
    }

    d.UseProgram(0);
    for(auto prog : {build,depth,lookup}) d.DeleteProgram(prog);
    d.DeleteQueries(GLsizei(timestamps.size()),timestamps.data());
    d.DeleteFramebuffers(1,&fb);
    d.DeleteVertexArrays(1,&vao);
    glDeleteTextures(1,&pool);
    d.DeleteBuffers(GLsizei(b.size()),b.data());
    require(!d.errors && glGetError()==GL_NO_ERROR,"GL error or high severity message");
    return 0;
} catch(const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
