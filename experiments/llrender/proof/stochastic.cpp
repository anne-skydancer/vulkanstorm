// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gl46/context_win32.h"
#include "../core/stochastic.h"
#include "../../../indra/newview/llstochasticstate.h"
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>

namespace
{
using namespace render::stochastic;
using render::gl46::Context;
using Clock=std::chrono::steady_clock;
constexpr int width=192, height=128, samples=8, pixels=width*height*samples;
constexpr int draws=1024;
static_assert(LLStochasticEngine::TRANSPARENCY_SAMPLES==samples);
#define require(...) do { if (!(__VA_ARGS__)) throw std::runtime_error("stochastic line "+std::to_string(__LINE__)); } while (false)

template<class T> T load(const char* name)
{
    auto proc=wglGetProcAddress(name);
    auto v=reinterpret_cast<std::intptr_t>(proc);
    require(v < -1 || v > 3);
    return reinterpret_cast<T>(proc);
}

GLuint link(Context& gl, const char* vs, const char* fs)
{
    GLuint program=gl.CreateProgram();
    const auto attach=[&](GLenum type,const char* path) {
        std::ifstream file(path);
        require(file.good());
        std::string source(std::istreambuf_iterator<char>(file),{});
        const char* p=source.c_str();
        GLuint shader=gl.CreateShader(type);
        gl.ShaderSource(shader,1,&p,nullptr);
        gl.CompileShader(shader);
        GLint ok{};
        gl.GetShaderiv(shader,GL_COMPILE_STATUS,&ok);
        if (!ok) {
            char log[4096]{};
            gl.GetShaderInfoLog(shader,sizeof(log),nullptr,log);
            throw std::runtime_error(log);
        }
        gl.AttachShader(program,shader);
        gl.DeleteShader(shader);
    };
    attach(GL_VERTEX_SHADER,vs);
    attach(GL_FRAGMENT_SHADER,fs);
    gl.LinkProgram(program);
    GLint ok{};
    gl.GetProgramiv(program,GL_LINK_STATUS,&ok);
    if (!ok) {
        char log[4096]{};
        gl.GetProgramInfoLog(program,sizeof(log),nullptr,log);
        throw std::runtime_error(log);
    }
    return program;
}

struct Face { float x,y,size,z,r,g,b,a; Word seed,frame; };
static_assert(sizeof(Face)==40);
enum class Wall { none,left,right };
struct Scene
{
    std::vector<Face> faces;
    std::vector<Packet> packets;
    Wall wall{};
    Bound opaque{};
    std::uint64_t epoch{};
    void add(Face f,Word rank=0)
    {
        const auto i=Word(faces.size());
        faces.push_back(f);
        // Flat-z affine quads, corner magnitudes <= 1, rank <= 2.
        // Expand by a pixel and allow 1/1024 in D24 forward depth
        // for the pull (at most 12 units) and raster rounding.
        require(rank<=2 && f.size>0);
        Bound bounds={epoch,(1+f.x-f.size)*width/2-1,(1+f.y-f.size)*height/2-1,
                          (1+f.x+f.size)*width/2+1,(1+f.y+f.size)*height/2+1,f.z-1.f/1024};
        packets.push_back({6*(i%2),6,i,rank,0,0,bounds});
    }
};

Scene crowd(Word frame,Wall wall,bool stale=false)
{
    Scene s;
    s.epoch=frame+10;
    s.wall=wall;
    if (wall!=Wall::none) {
        const float left=(wall==Wall::left || stale)?0:width/2;
        s.opaque={s.epoch-stale,left,0,left+width/2,height,.251f};
    }
    Word rng=912428;
    const auto next=[&](){ rng=rng*1664525u+1013904223u; return (rng>>8)/16777216.f; };
    for (Word i=0;i<draws;++i)
    {
        Face f{next()*2-1,next()*2-1,.035f+next()*.09f,.0625f+next()*.875f,
               next(),next(),next(),next(),i*377779u+59,frame};
        if (i%37==0) f.a=0;
        if (i%53==0) f.a=1;
        if (i%71==0) f.z=.25f; // coincident with the opaque surface
        if (i%64==2) {
            const auto& p=s.faces[i-2];
            f.x=p.x; f.y=p.y; f.z=p.z; f.size=p.size;
        }
        s.add(f,i%64==2?1:0);
    }
    return s;
}

struct Comparison
{
    int colour{},transmission{},total{};
    float colourMax{},transmissionMax{};
    void report() const
    {
        std::cout<<colour<<' '<<transmission<<' '<<total<<' '
                 <<colourMax<<' '<<transmissionMax<<'\n';
    }
};

struct Image
{
    using Pixel=std::array<float,4>;
    std::vector<Pixel> colour=std::vector<Pixel>(pixels),aux=std::vector<Pixel>(pixels);
    void compare(const Image& other,Comparison& diff) const
    {
        for (int i=0;i<pixels;++i) {
            require(!std::memcmp(&aux[i][2],&other.aux[i][2],2*sizeof(float)));
            bool a0=std::memcmp(&colour[i],&other.colour[i],sizeof(Pixel))!=0;
            bool b0=std::memcmp(&aux[i],&other.aux[i],2*sizeof(float))!=0;
            if (!a0 && !b0) continue;
            ++diff.total;
            diff.colour+=a0;
            diff.transmission+=b0;
            for (int j=0;j<4;++j) {
                const float a=std::abs(colour[i][j]-other.colour[i][j]);
                const float b=std::abs(aux[i][j]-other.aux[i][j]);
                require(std::isfinite(a) && std::isfinite(b));
                diff.colourMax=std::max(diff.colourMax,a);
                diff.transmissionMax=std::max(diff.transmissionMax,b);
            }
        }
    }
    void exact(const Image& other) const
    {
        Comparison d;
        compare(other,d);
        require(d.total==0);
    }
    void save(std::ofstream& file) const
    {
        for (const auto* p:{&colour,&aux})
            file.write(reinterpret_cast<const char*>(p->data()),pixels*sizeof(Pixel));
        require(file.good());
    }
};

enum Route { direct,mdi,culled,resident };
enum Treatment { standard, oddEven, lowHigh, fullRate, unblended, transOnly, accumOnly };

struct Harness
{
    // One short-lived, exclusive test context owns every allocation.
    Context gl;
    PFNGLTEXTURESTORAGE2DMULTISAMPLEPROC storage=load<PFNGLTEXTURESTORAGE2DMULTISAMPLEPROC>("glTextureStorage2DMultisample");
    PFNGLDRAWELEMENTSINSTANCEDBASEVERTEXBASEINSTANCEPROC draw=load<PFNGLDRAWELEMENTSINSTANCEDBASEVERTEXBASEINSTANCEPROC>("glDrawElementsInstancedBaseVertexBaseInstance");
    PFNGLBLENDFUNCSEPARATEPROC blend=load<PFNGLBLENDFUNCSEPARATEPROC>("glBlendFuncSeparate");
    PFNGLNAMEDBUFFERDATAPROC upload=load<PFNGLNAMEDBUFFERDATAPROC>("glNamedBufferData");
    PFNGLSAMPLEMASKIPROC sampleMask=load<PFNGLSAMPLEMASKIPROC>("glSampleMaski");
    PFNGLMINSAMPLESHADINGPROC sampleRate=load<PFNGLMINSAMPLESHADINGPROC>("glMinSampleShading");
    GLuint mark=link(gl,"face.glsl","mark.glsl");
    GLuint ref=link(gl,"face.glsl","resident.glsl");
    GLuint colour=link(gl,"face.glsl","colour.glsl");
    GLuint inspect=link(gl,"screen.glsl","inspect.glsl");
    GLuint buffers[4]{},vao{},ms{},output{},textures[6]{};
    Plan plan;
    Comparison diffs[4]{};
    explicit Harness(bool halfAccum,bool halfTrans)
    {
        for (auto [name,value]:{std::pair{"st_samples",8},{"st_samples_hw",8},{"st_mode",2}}) {
            const auto loc=gl.GetUniformLocation(ref,name);
            require(loc>=0);
            gl.ProgramUniform1i(ref,loc,value);
        }
        gl.ClipControl(GL_LOWER_LEFT,GL_ZERO_TO_ONE);
        glDisable(GL_DITHER);
        gl.CreateTextures(GL_TEXTURE_2D,1,textures);
        gl.TextureStorage2D(textures[0],1,GL_R32UI,2048,11);
        gl.TextureParameteri(textures[0],GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        gl.TextureParameteri(textures[0],GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        auto table=LLStochasticEngine::transparencyTable();
        require(table.size()==2048*11);
        gl.TextureSubImage2D(textures[0],0,0,0,2048,11,GL_RED_INTEGER,GL_UNSIGNED_INT,table.data());
        gl.BindTextureUnit(0,textures[0]);
        gl.CreateFramebuffers(1,&ms);
        gl.CreateFramebuffers(1,&output);
        gl.CreateTextures(GL_TEXTURE_2D_MULTISAMPLE,3,textures+1);
        gl.CreateTextures(GL_TEXTURE_2D,2,textures+4);
        const GLenum format[]={GLenum(halfAccum?GL_RGBA16F:GL_RGBA32F),
                               GLenum(halfTrans?GL_RG16F:GL_RG32F),GL_DEPTH_COMPONENT24};
        for (int i=0;i<3;++i)
        {
            storage(textures[1+i],samples,format[i],width,height,GL_TRUE);
            gl.NamedFramebufferTexture(ms,i==2?GL_DEPTH_ATTACHMENT:GL_COLOR_ATTACHMENT0+i,textures[1+i],0);
            gl.BindTextureUnit(1+i,textures[1+i]);
            if (i<2) {
                gl.TextureStorage2D(textures[4+i],1,GL_RGBA32F,width*samples,height);
                gl.NamedFramebufferTexture(output,GL_COLOR_ATTACHMENT0+i,textures[4+i],0);
            }
        }
        GLenum attachments[]={GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1};
        gl.NamedFramebufferDrawBuffers(output,2,attachments);
        for (auto f:{ms,output}) require(gl.CheckNamedFramebufferStatus(f,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
        const float corners[]={-1,-1,1,-1,1,1,-1,1,-1,-.5f,.5f,-1,1,.5f,-.5f,1};
        const Word indices[]={0,1,2,0,2,3,4,5,6,4,6,7};
        gl.CreateBuffers(4,buffers);
        gl.NamedBufferStorage(buffers[0],sizeof(corners),corners,0);
        gl.NamedBufferStorage(buffers[1],sizeof(indices),indices,0);
        gl.CreateVertexArrays(1,&vao);
        gl.VertexArrayElementBuffer(vao,buffers[1]);
        gl.VertexArrayVertexBuffer(vao,0,buffers[0],0,8);
        gl.VertexArrayVertexBuffer(vao,1,buffers[2],0,sizeof(Face));
        gl.VertexArrayBindingDivisor(vao,1,1);
        gl.VertexArrayAttribFormat(vao,0,2,GL_FLOAT,GL_FALSE,0);
        gl.VertexArrayAttribFormat(vao,1,4,GL_FLOAT,GL_FALSE,0);
        gl.VertexArrayAttribFormat(vao,2,4,GL_FLOAT,GL_FALSE,16);
        gl.VertexArrayAttribIFormat(vao,3,2,GL_UNSIGNED_INT,32);
        for (int i=0;i<4;++i) {
            gl.VertexArrayAttribBinding(vao,i,i?1:0);
            gl.EnableVertexArrayAttrib(vao,i);
        }
        gl.BindVertexArray(vao);
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,buffers[3]);
        check();
    }
    void check() { require(!gl.errors && glGetError()==GL_NO_ERROR); }

    void render(const Scene& scene,Route path,Treatment treatment=standard)
    {
        const bool indirect=path==mdi || path==culled;
        upload(buffers[2],sizeof(Face)*scene.faces.size(),scene.faces.data(),GL_STREAM_DRAW);
        if (indirect) {
            plan.compile(scene.packets,scene.epoch,path==culled?scene.opaque:Bound{});
            if (!plan.commands.empty())
                upload(buffers[3],sizeof(Indexed)*plan.commands.size(),plan.commands.data(),GL_STREAM_DRAW);
        }
        gl.BindFramebuffer(GL_FRAMEBUFFER,ms);
        glViewport(0,0,width,height);
        glEnable(GL_MULTISAMPLE);
        glDisable(GL_SCISSOR_TEST);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        glEnable(GL_POLYGON_OFFSET_FILL);
        const float zero[4]{},one[]={1.f,0.f,0.f,0.f};
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        gl.ClearNamedFramebufferfv(ms,GL_COLOR,0,zero);
        glDrawBuffer(GL_COLOR_ATTACHMENT1);
        gl.ClearNamedFramebufferfv(ms,GL_COLOR,0,one);
        glClearDepth(1);
        glClear(GL_DEPTH_BUFFER_BIT);
        if (scene.wall!=Wall::none) {
            glEnable(GL_SCISSOR_TEST);
            glScissor(scene.wall==Wall::left?0:width/2,0,width/2,height);
            glClearDepth(.25);
            glClear(GL_DEPTH_BUFFER_BIT);
            glDisable(GL_SCISSOR_TEST);
        }
        for (int pass=0;pass<3;++pass) {
            if ((treatment==transOnly && pass!=0) || (treatment==accumOnly && pass!=2)) continue;
            glDepthMask(pass==1);
            glDrawBuffer(pass==0?GL_COLOR_ATTACHMENT1:pass==1?GL_NONE:GL_COLOR_ATTACHMENT0);
            gl.UseProgram(pass==1?(path==resident?ref:mark):colour);
            if (pass==1 || treatment==unblended) glDisable(GL_BLEND);
            else {
                glEnable(GL_BLEND);
                if (pass==0) glBlendFunc(GL_ZERO,GL_ONE_MINUS_SRC_ALPHA);
                else blend(GL_SRC_ALPHA,GL_ONE,GL_ONE,GL_ONE);
            }
            if (treatment==fullRate && pass!=1) {
                glEnable(GL_SAMPLE_SHADING);
                sampleRate(1.f);
            }
            if ((treatment==oddEven || treatment==lowHigh) && pass!=1) {
                // Partition the complete ordered stream, not each face.
                // Every covered sample is still blended exactly once.
                const Word mask=treatment==oddEven?0x55u:0x0fu;
                glEnable(GL_SAMPLE_MASK);
                sampleMask(0,mask);
                submit(scene,pass,indirect);
                sampleMask(0,mask^0xffu);
                submit(scene,pass,indirect);
                glDisable(GL_SAMPLE_MASK);
            } else submit(scene,pass,indirect);
            if (treatment==fullRate && pass!=1) glDisable(GL_SAMPLE_SHADING);
        }
    }

    void submit(const Scene& scene,int pass,bool indirect)
    {
        const auto offset=[&](Word rank){glPolygonOffset(-1.f/256,(pass==2?-2.f:-1.f)-5.f*rank);};
        if (indirect) {
            for (const Run& run:plan.runs) {
                offset(run.rank);
                gl.MultiDrawElementsIndirect(GL_TRIANGLES,GL_UNSIGNED_INT,
                    reinterpret_cast<void*>(sizeof(Indexed)*run.first),run.count,0);
            }
        } else {
            Word rank=~0u;
            for (const auto& p:scene.packets) {
                if (rank!=p.rank) {rank=p.rank; offset(rank);}
                draw(GL_TRIANGLES,p.count,GL_UNSIGNED_INT,reinterpret_cast<void*>(sizeof(Word)*p.firstIndex),
                     1,p.baseVertex,p.instance);
            }
        }
    }

    Image read()
    {
        gl.BindFramebuffer(GL_FRAMEBUFFER,output);
        glViewport(0,0,width*samples,height);
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_POLYGON_OFFSET_FILL);
        gl.UseProgram(inspect);
        glDrawArrays(GL_TRIANGLES,0,3);
        Image image;
        for (int i=0;i<2;++i)
            gl.GetTextureImage(textures[4+i],0,GL_RGBA,GL_FLOAT,pixels*sizeof(Image::Pixel),
                               (i?image.aux:image.colour).data());
        check();
        return image;
    }
    Image compare(const Scene& scene,std::ofstream& file,bool partition)
    {
        render(scene,resident,partition?lowHigh:standard);
        auto oracle=read();
        oracle.exact(read()); // independent fullscreen draw and read of unchanged storage
        for (Route path:{resident,direct,mdi,culled}) {
            render(scene,path,partition?oddEven:standard);
            oracle.exact(read());
        }
        if (partition) {
            // Same comparison against the native half-float path is
            // diagnostic only. Its direct control varies on redraw.
            render(scene,resident);
            auto native=read();
            native.exact(read());
            for (Route path:{resident,direct,mdi,culled}) {
                render(scene,path);
                native.compare(read(),diffs[path]);
            }
        } else {
            // A partition may never silently lose lanes or double-apply
            // a blend. Compare both variants to unsplit 32-bit storage.
            for (auto mask:{lowHigh,oddEven}) {
                render(scene,culled,mask);
                oracle.exact(read());
            }
        }
        if (file.is_open()) oracle.save(file);
        return oracle;
    }

    void time(const Scene& s,Treatment treatment)
    {
        constexpr int rounds=48, routes=3;
        GLuint ids[rounds*routes*2];
        double cpu[rounds*routes];
        gl.GenQueries(rounds*routes*2,ids);
        for (int i=0;i<6;++i) for (int j=0;j<routes;++j) render(s,Route(j),treatment);
        glFinish();
        const auto route=[](int i){return (i+i/routes)%routes;};
        for (int i=0;i<rounds*routes;++i) {
            gl.QueryCounter(ids[i*2],GL_TIMESTAMP);
            auto start=Clock::now();
            render(s,Route(route(i)),treatment);
            cpu[i]=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            gl.QueryCounter(ids[i*2+1],GL_TIMESTAMP);
        }
        for (int i=0;i<rounds*routes;++i) {
            GLuint64 a,b;
            gl.GetQueryObjectui64v(ids[2*i],GL_QUERY_RESULT,&a);
            gl.GetQueryObjectui64v(ids[2*i+1],GL_QUERY_RESULT,&b);
            require(b>a);
            std::cout<<route(i)<<' '<<cpu[i]<<' '<<(b-a)/1e6<<'\n';
        }
        gl.DeleteQueries(rounds*routes*2,ids);
        check();
    }
};
} // anonymous

void validate(bool fp16,bool timers)
{
    std::ofstream file(fp16?"partition.bin":"reference.bin",std::ios::binary);
    require(file.is_open());
    Harness test(fp16,fp16);
    if (!fp16) std::cout<<glGetString(GL_RENDERER)<<'\n'<<glGetString(GL_VERSION)<<'\n';
    Scene simple;
    simple.epoch=1;
    simple.add({0,0,.6f,.5f,1,0,0,.5f,101,0});
    auto half=test.compare(simple,file,fp16);
    // Keep every sample inside one triangle. The diagonal has two seeds.
    constexpr int center=(height/2*width+width/2+16)*samples;
    int winners=0;
    for (int i=center;i<center+samples;++i) {
        require(half.aux[i][0]==.5f && half.colour[i]==Image::Pixel{.5f,0,0,.5f});
        winners+=half.aux[i][2]<1;
    }
    require(winners==4);
    simple.faces[0].a=1;
    simple.add({0,0,.6f,.5f,0,1,0,1,77,0},1);
    auto pair=test.compare(simple,file,fp16);
    for (int i=center;i<center+samples;++i)
        require(pair.aux[i][0]==0 && pair.colour[i]==Image::Pixel{0,1,0,1});

    auto first=test.compare(crowd(0,Wall::none),file,fp16);
    require(test.plan.commands.size()==draws);
    auto next=test.compare(crowd(1,Wall::none),file,fp16);
    int changed=0;
    for (int i=0;i<pixels;++i) {
        require(next.aux[i][0]==first.aux[i][0]);
        changed+=next.aux[i][2]!=first.aux[i][2];
    }
    require(changed>pixels/10);
    test.compare(crowd(7,Wall::right,true),file,fp16);
    require(test.plan.commands.size()==draws);
    auto s=crowd(65535,Wall::left);
    test.compare(s,file,fp16);
    auto& plan=test.plan;
    require(!plan.commands.empty() && plan.commands.size()<draws);
    Plan unculled;
    unculled.compile(s.packets,s.epoch);
    require(unculled.commands.size()==draws && unculled.runs.size()<draws);

    if (fp16) {
        for (Route path:{resident,direct,mdi,culled}) test.diffs[path].report();
        if (timers) test.time(s,oddEven);
        return;
    }
    std::cout<<R"({"width":)"<<width<<R"(,"height":)"<<height<<R"(,"samples":8,"cases":6,"routes_vs_control":3)"
             <<R"(,"sample_comparisons":)"<<pixels*6*3<<R"(,"mismatches":0,"depth_changed_with_frame":)"<<changed
             <<R"(,"timed_faces":)"<<draws<<R"(,"after_rejection":)"<<plan.commands.size()
             <<R"(,"draw_calls_direct":)"<<draws*3<<R"(,"draw_calls_mdi":)"<<unculled.runs.size()*3
             <<R"(,"draw_calls_culled":)"<<plan.runs.size()*3<<"}\n";
    if (timers) test.time(s,standard);
}

void isolate(bool halfAccum,bool halfTrans)
{
    Harness test(halfAccum,halfTrans);
    auto s=crowd(0,Wall::none);
    for (auto treatment:{standard,transOnly,accumOnly,unblended,fullRate}) {
        test.render(s,resident,treatment);
        auto reference=test.read();
        Comparison d;
        for (int i=0;i<8;++i) {
            test.render(s,resident,treatment);
            auto next=test.read();
            next.exact(test.read());
            reference.compare(next,d);
        }
        if (!halfAccum || treatment==transOnly) require(!d.colour);
        if (!halfTrans || treatment==accumOnly) require(!d.transmission);
        if (treatment==unblended) require(!d.total);
        d.report();
    }
}
int main(int argc,char**) try
{
    validate(false,argc>1);
    validate(true,argc>1);
    isolate(true,true);
    isolate(true,false);
    isolate(false,true);
    isolate(false,false);
    return 0;
}
catch (const std::exception& e) {std::cerr<<e.what()<<'\n'; return 1;}
