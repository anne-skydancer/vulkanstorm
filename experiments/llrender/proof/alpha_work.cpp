// SPDX-License-Identifier: GPL-3.0-or-later
#include "alpha_fixture.h"
#include "../core/stochastic.h"
#include "../core/alpha_visibility.h"
#include "../../../indra/newview/llstochasticstate.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace
{
using namespace render::stochastic;
using alpha_fixture::link;
using alpha_fixture::load;
using render::gl46::Context;
constexpr int side=512, samples=8, pixels=side*side*samples;
static_assert(LLStochasticEngine::TRANSPARENCY_SAMPLES==samples);
#define CHECK(...) do { if (!(__VA_ARGS__)) throw std::runtime_error("alpha work line "+std::to_string(__LINE__)); } while(false)

struct Vertex { float pos[3], normal[3], uv[2]; };
struct Part { float tint[4]; Word layer,seed,frame,bits,first,count; };
static_assert(sizeof(Vertex)==32 && sizeof(Part)==40);
using Image=std::vector<std::array<float,4>>;

template<class T>
std::vector<T> read(std::ifstream& in,Word count)
{
    CHECK(count && count<=128*1024*1024/sizeof(T));
    std::vector<T> out(count);
    CHECK(in.read(reinterpret_cast<char*>(out.data()),count*sizeof(T)));
    return out;
}

void controls()
{
    Visibility v{1,1,true,true,false,false};
    CHECK(v.omit());
    v.bindingEpoch=2;
    CHECK(!v.omit());
    v.clearEpoch=2;
    v.possibleGlare=true;
    CHECK(!v.omit());
    v.possibleGlare=false;
    v.otherOutputs=true;
    CHECK(!v.omit());
    v.otherOutputs=false;
    v.ordinaryBlend=false;
    CHECK(!v.omit());
    v.ordinaryBlend=true;
    v.clearAtAllSamples=false;
    CHECK(!v.omit());
    CHECK(!Visibility{}.omit());
    // A cached result for a previous texture must not suppress the new
    // image. Joining the neighbouring runs preserves both primitive IDs.
    std::array<Packet,3> list{};
    for (Word i=0;i<list.size();++i) {
        list[i].count=3;
        list[i].instance=i;
        list[i].firstIndex=i*3;
    }
    list[1].state=1;
    list[1].opacity={2,1,true,true,false,false};
    Plan plan;
    plan.compile(list,1);
    CHECK(plan.commands.size()==3 && plan.runs.size()==3);
    list[1].opacity.clearEpoch=2;
    plan.compile(list,1);
    CHECK(plan.commands.size()==2 && plan.runs.size()==1 && plan.runs.front().count==2);
    CHECK(plan.commands[0].baseInstance==0 && plan.commands[1].baseInstance==2);
}

enum Route { baseline, gated, early, compact, covered, selected, badGloss, badClear };
struct Group { Word first{},count{}; };
struct Work
{
    // Private context per fixture process. All texture storage is immutable.
    Context gl;
    PFNGLTEXTURESTORAGE2DMULTISAMPLEPROC storage=load<PFNGLTEXTURESTORAGE2DMULTISAMPLEPROC>("glTextureStorage2DMultisample");
    PFNGLBLENDFUNCSEPARATEPROC blend=load<PFNGLBLENDFUNCSEPARATEPROC>("glBlendFuncSeparate");
    PFNGLTEXTURESUBIMAGE3DPROC setArray=load<PFNGLTEXTURESUBIMAGE3DPROC>("glTextureSubImage3D");
    PFNGLCOPYIMAGESUBDATAPROC copy=load<PFNGLCOPYIMAGESUBDATAPROC>("glCopyImageSubData");
    GLuint opaque=link(gl,"project","occluder"),total=link(gl,"project","total");
    GLuint depth=link(gl,"project","depth8"),inspect=link(gl,"screen","inspect");
    GLuint shade[5]{link(gl,"project","reference"),link(gl,"project","gated"),
                    link(gl,"project","early"),link(gl,"project","brokenGloss"),
                    link(gl,"project","coveredLight")};
    GLuint transmit=link(gl,"project","coveredTotal"),writeDepth=link(gl,"project","coveredDepth");

    GLuint ms{},view{},vao{},tex[9]{},buf[4]{};
    Group blockers,all,kept,unsafe;
    std::uint64_t triangles{},skipped{};
    void check() { CHECK(!gl.errors && glGetError()==GL_NO_ERROR); }
    explicit Work(const char* path)
    {
        std::ifstream in(path,std::ios::binary);
        const auto header=read<Word>(in,4);
        const auto vertices=read<Vertex>(in,header[0]);
        const auto indices=read<Word>(in,header[1]);
        const auto parts=read<Part>(in,header[2]);
        const Word layers=header[3];
        CHECK(layers && layers<=2048 && *std::max_element(indices.begin(),indices.end())<vertices.size());
        const auto rgba=read<unsigned char>(in,layers*64*64*4);
        CHECK(in.peek()==std::char_traits<char>::eof());
        // Compute once per complete fixture texture at load. Only one mip,
        // repeat addressing, linear filtering, no border colour or UV override.
        std::vector<bool> clear(layers,true);
        for (std::size_t k=3;k<rgba.size();k+=4) if (rgba[k]) clear[k/(64*64*4)]=false;
        std::vector<Indexed> list;
        const auto append=[&](Group& group,int which) {
            group.first=Word(list.size());
            std::vector<Packet> packets;
            for (Word i=0;i<parts.size();++i) {
                const auto& p=parts[i];
                CHECK(p.layer<layers && p.count && p.count%3==0 &&
                      std::uint64_t(p.first)+p.count<=indices.size());
                const bool transparent=(p.bits&8)!=0;
                if (transparent!=(which!=0)) continue;
                if (which==1) triangles+=p.count/3;
                if (which==3 && clear[p.layer]) continue; // deliberate loss of reflected glass
                Packet packet{p.first,p.count,i,0,0,0,{}};
                if (which==2) {
                    packet.opacity={1,1,clear[p.layer],transparent,bool(p.bits&1),bool(p.bits&16)};
                    if (packet.opacity.omit()) skipped+=p.count/3;
                }
                packets.push_back(packet);
            }
            Plan plan;
            plan.compile(packets,1);
            CHECK(plan.runs.size()<=1);
            group.count=Word(plan.commands.size());
            list.insert(list.end(),plan.commands.begin(),plan.commands.end());
        };
        append(blockers,0); append(all,1); append(kept,2); append(unsafe,3);
        CHECK(all.count>0 && blockers.count>0);
        gl.CreateBuffers(4,buf);
        const auto store=[&](int i, const auto& data) {
            gl.NamedBufferStorage(buf[i],data.size()*sizeof(data[0]),data.data(),0);
        };
        store(0,vertices); store(1,indices); store(2,parts); store(3,list);
        gl.CreateVertexArrays(1,&vao);
        gl.VertexArrayElementBuffer(vao,buf[1]);
        gl.VertexArrayVertexBuffer(vao,0,buf[0],0,sizeof(Vertex));
        gl.VertexArrayVertexBuffer(vao,1,buf[2],0,sizeof(Part));
        gl.VertexArrayBindingDivisor(vao,1,1);
        gl.VertexArrayAttribFormat(vao,0,3,GL_FLOAT,GL_FALSE,0);
        gl.VertexArrayAttribFormat(vao,1,3,GL_FLOAT,GL_FALSE,12);
        gl.VertexArrayAttribFormat(vao,2,2,GL_FLOAT,GL_FALSE,24);
        gl.VertexArrayAttribFormat(vao,3,4,GL_FLOAT,GL_FALSE,0);
        gl.VertexArrayAttribIFormat(vao,4,4,GL_UNSIGNED_INT,16);
        for (Word i=0;i<5;++i) {
            gl.VertexArrayAttribBinding(vao,i,i>=3);
            gl.EnableVertexArrayAttrib(vao,i);
        }
        gl.BindVertexArray(vao);
        gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER,buf[3]);
        gl.ClipControl(GL_LOWER_LEFT,GL_ZERO_TO_ONE);
        glDisable(GL_DITHER);
        gl.CreateTextures(GL_TEXTURE_2D,1,tex);
        gl.TextureStorage2D(tex[0],1,GL_R32UI,2048,11);
        auto masks=LLStochasticEngine::transparencyTable();
        CHECK(masks.size()==2048*11);
        gl.TextureSubImage2D(tex[0],0,0,0,2048,11,GL_RED_INTEGER,GL_UNSIGNED_INT,masks.data());
        gl.CreateTextures(GL_TEXTURE_2D_ARRAY,1,tex+4);
        gl.TextureStorage3D(tex[4],1,GL_RGBA8,64,64,layers);
        setArray(tex[4],0,0,0,0,64,64,layers,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
        gl.CreateTextures(GL_TEXTURE_2D,1,tex+5);
        gl.TextureStorage2D(tex[5],1,GL_R32F,side,side);
        std::vector<float> lamps(side*side);
        for (int i=0;i<side*side;++i)
            lamps[i]=((i%side)/23+(i/side)/29)%3==0?.93f:.14f;
        gl.TextureSubImage2D(tex[5],0,0,0,side,side,GL_RED,GL_FLOAT,lamps.data());
        for (int i:{0,4,5}) {
            gl.TextureParameteri(tex[i],GL_TEXTURE_MAG_FILTER,i==4?GL_LINEAR:GL_NEAREST);
            gl.TextureParameteri(tex[i],GL_TEXTURE_MIN_FILTER,i==4?GL_LINEAR:GL_NEAREST);
            gl.BindTextureUnit(i,tex[i]);
        }
        gl.CreateFramebuffers(1,&ms);
        gl.CreateFramebuffers(1,&view);
        gl.CreateTextures(GL_TEXTURE_2D_MULTISAMPLE,3,tex+1);
        gl.CreateTextures(GL_TEXTURE_2D,2,tex+6);
        gl.CreateTextures(GL_TEXTURE_2D_MULTISAMPLE,1,tex+8);
        const GLenum formats[]={GL_RGBA32F,GL_RG32F,GL_DEPTH_COMPONENT24};
        for (int i=0;i<3;++i) {
            storage(tex[1+i],samples,formats[i],side,side,GL_TRUE);
            gl.NamedFramebufferTexture(ms,i==2?GL_DEPTH_ATTACHMENT:GL_COLOR_ATTACHMENT0+i,tex[1+i],0);
            if (i<2) {
                gl.TextureStorage2D(tex[6+i],1,GL_RGBA32F,side*samples,side);
                gl.NamedFramebufferTexture(view,GL_COLOR_ATTACHMENT0+i,tex[6+i],0);
            }
        }
        storage(tex[8],samples,GL_DEPTH_COMPONENT24,side,side,GL_TRUE);
        const GLenum outputs[]={GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1};
        gl.NamedFramebufferDrawBuffers(view,2,outputs);
        for (auto f:{ms,view}) CHECK(gl.CheckNamedFramebufferStatus(f,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
        setupDepth(side);
    }
    void setupDepth(int extent)
    {
        gl.BindFramebuffer(GL_FRAMEBUFFER,ms);
        glViewport(0,0,extent,extent);
        glEnable(GL_MULTISAMPLE);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_BLEND);
        glDepthFunc(GL_LEQUAL);
        glDrawBuffer(GL_NONE);
        glClearDepth(1);
        glClear(GL_DEPTH_BUFFER_BIT);
        gl.UseProgram(opaque);
        submit(blockers);
        preserve(tex[3],tex[8]);
        check();
    }
    void submit(Group g)
    {
        if (g.count) gl.MultiDrawElementsIndirect(GL_TRIANGLES,GL_UNSIGNED_INT,
            reinterpret_cast<void*>(g.first*sizeof(Indexed)),g.count,0);
    }
    void preserve(GLuint src,GLuint dst)
    {
        copy(src,GL_TEXTURE_2D_MULTISAMPLE,0,0,0,0,dst,GL_TEXTURE_2D_MULTISAMPLE,0,0,0,0,side,side,1);
    }
    void prepare(int extent=side)
    {
        for (int i=1;i<=3;++i) gl.BindTextureUnit(i,0);
        gl.BindFramebuffer(GL_FRAMEBUFFER,ms);
        glViewport(0,0,extent,extent);
        const float zero[4]{},one[]={1.f,0.f,0.f,0.f};
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        gl.ClearNamedFramebufferfv(ms,GL_COLOR,0,zero);
        glDrawBuffer(GL_COLOR_ATTACHMENT1);
        gl.ClearNamedFramebufferfv(ms,GL_COLOR,0,one);
        preserve(tex[8],tex[3]);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_STENCIL_TEST);
    }
    void run(Route route,GLuint* stamp=nullptr)
    {
        const Group g=route==compact || route==covered || route==selected ? kept : route==badClear ? unsafe : all;
        if (stamp) gl.QueryCounter(stamp[0],GL_TIMESTAMP);
        glPolygonOffset(-1.f/256,-1);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ZERO,GL_ONE_MINUS_SRC_ALPHA);
        gl.UseProgram(route==covered ? transmit : total);
        submit(g);
        if (stamp) gl.QueryCounter(stamp[1],GL_TIMESTAMP);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        glDrawBuffer(GL_NONE);
        gl.UseProgram(route==covered ? writeDepth : depth);
        submit(g);
        if (stamp) gl.QueryCounter(stamp[2],GL_TIMESTAMP);
        glPolygonOffset(-1.f/256,-2);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        blend(GL_SRC_ALPHA,GL_ONE,GL_ONE,GL_ONE);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        constexpr int variant[]={0,1,2,2,4,0,3,2};
        gl.UseProgram(shade[variant[route]]);
        submit(g);
        if (stamp) gl.QueryCounter(stamp[3],GL_TIMESTAMP);
    }
    Image image(Route r)
    {
        prepare(); run(r);
        gl.BindFramebuffer(GL_FRAMEBUFFER,view);
        for (int i=1;i<=3;++i) gl.BindTextureUnit(i,tex[i]);
        glViewport(0,0,side*samples,side);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_BLEND);
        gl.UseProgram(inspect);
        glDrawArrays(GL_TRIANGLES,0,3);
        Image out(pixels*2);
        for (int i=0;i<2;++i)
            gl.GetTextureImage(tex[6+i],0,GL_RGBA,GL_FLOAT,pixels*sizeof(Image::value_type),out.data()+i*pixels);
        check();
        return out;
    }
    void compare(bool control)
    {
        const auto ref=image(baseline);
        int active=0,trans=0;
        for (int i=0;i<pixels;++i) {
            active+=ref[i][3]>0;
            trans+=ref[i+pixels][0]<1;
            for (int j=0;j<4;++j)
                CHECK(std::isfinite(ref[i][j]) && std::isfinite(ref[i+pixels][j]));
        }
        CHECK(active && trans);
        const auto different=[&](Route r) {
            const auto test=image(r);
            int n=0;
            for (int i=0;i<pixels*2;++i)
                n+=std::memcmp(&test[i],&ref[i],sizeof(test[i]))!=0;
            return n;
        };
        for (auto r:{baseline,gated,early,compact,covered,selected}) {
            int n=different(r);
            if (n) std::cerr<<"route "<<r<<" unequal "<<n<<'\n';
            CHECK(!n);
        }
        int gloss=0,glass=0;
        if (control) {
            gloss=different(badGloss); glass=different(badClear);
            CHECK(gloss && glass && skipped);
        }
        std::cout<<all.count<<' '<<kept.count<<' '<<triangles<<' '<<skipped<<' '
                 <<active<<' '<<trans<<' '<<gloss<<' '<<glass<<'\n';
    }
    void time(int extent)
    {
        constexpr int rounds=42,modes=6,n=rounds*modes;
        setupDepth(extent);
        std::array<GLuint,n*4> queries{};
        gl.GenQueries(int(queries.size()),queries.data());
        auto mode=[](int i) { return Route((i+i/modes)%modes); };
        for (int i=0;i<5*modes;++i) { prepare(extent); run(mode(i)); }
        glFinish();
        for (int i=0;i<n;++i) {
            prepare(extent);
            run(mode(i),queries.data()+4*i);
        }
        for (int i=0;i<n;++i) {
            GLuint64 t[4]{};
            for (int j=0;j<4;++j) gl.GetQueryObjectui64v(queries[i*4+j],GL_QUERY_RESULT,t+j);
            CHECK(t[3]>t[2] && t[2]>t[1] && t[1]>t[0]);
            std::cout<<mode(i);
            for (int j=1;j<=3;++j) std::cout<<' '<<(t[j]-t[j-1])/1.e6;
            std::cout<<'\n';
        }
        gl.DeleteQueries(int(queries.size()),queries.data());
        check();
    }
};
}
int main(int argc,char** argv) try
{
    CHECK(argc==4);
    controls();
    Work w(argv[1]);
    std::cout<<glGetString(GL_RENDERER)<<'\n'<<glGetString(GL_VERSION)<<'\n';
    w.compare(std::string(argv[2])=="control");
    if (std::string(argv[3])=="time") {
        w.time(side);
        w.time(side/2);
    }
    return 0;
}
catch (const std::exception& e) {std::cerr<<e.what()<<'\n'; return 1;}
