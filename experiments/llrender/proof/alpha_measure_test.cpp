// SPDX-License-Identifier: GPL-3.0-or-later
// Driver differential against the viewer's live stochastic measurement pass.
#include "alpha_fixture.h"
#include "../gl46/alpha_measure.h"
#include <array>
#include <cstdint>
#include <sstream>

namespace
{
using namespace render::gl46;
using alpha_fixture::load;
using Names=std::array<GLuint,4>;
constexpr GLenum outputs[]={GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1,GL_COLOR_ATTACHMENT2};

void check(bool value,const char* message)
{
    if (!value) throw std::runtime_error(message);
}

constexpr auto vertex=R"GLSL(#version 460 core
void main()
{
    gl_Position=vec4(gl_VertexID==1 ? 3 : -1,gl_VertexID==2 ? 3 : -1,0,1);
}
)GLSL";

// gl_SampleID forces a separate invocation for every lane. The first
// pixels are controls. The rest mix HDR, coverage and opaque depth.
constexpr auto lanes=R"GLSL(#version 460 core
layout(location=0) out vec4 accum;
layout(location=1) out vec2 throughGlow;
uniform int width;
float nextValue(inout uint x)
{
    x=x*1664525u+1013904223u;
    return float(x>>8u)/16777216.0;
}
void main()
{
    int id=int(gl_FragCoord.x)+width*int(gl_FragCoord.y);
    int s=gl_SampleID;
    float bad=uintBitsToFloat(0x7fc00000u), inf=uintBitsToFloat(0x7f800000u);
    accum=vec4(0);
    throughGlow=vec2(1,0);
    gl_FragDepth=.75;
    switch (id)
    {
    case 0: break;
    case 1: throughGlow.y=s==7 ? .5 : 0; break;
    case 2: throughGlow.x=s==7 ? 0 : 1; break;
    case 3:
        accum=vec4(.25,.5,.75,.5);
        throughGlow.x=.5;
        gl_FragDepth=s==0 ? .25 : s==7 ? .5 : .75;
        break;
    case 4:
        accum=vec4(1);
        accum[s%4]=bad;
        throughGlow=vec2(bad);
        break;
    case 5:
        accum=vec4(inf,-inf,65504,inf);
        throughGlow=vec2(-inf,inf);
        break;
    case 6: if (s==7) accum=vec4(8,4,2,1); break;
    case 7:
        gl_FragDepth=s==0 ? .25 : s==1 ? .5 : .75-4e-6;
        break;
    case 8:
        accum=vec4(float(s%2),0,0,1);
        break;
    case 9:
        accum=vec4(65504,0,1,s<4 ? 9e-6 : 1.1e-5);
        break;
    case 10:
        accum=vec4(-1);
        throughGlow=vec2(inf,-inf);
        break;
    case 11:
        gl_FragDepth=s==0 ? .25 : s==1 ? .5 : .75-2e-5;
        break;
    case 12:
    case 13:
    case 14:
        accum=vec4(.001);
        throughGlow.x=.999;
        if (s==7) gl_FragDepth=id==12 ? 0. : id==13 ? .75-2e-5 : .75-4e-6;
        break;
    default:
        uint r=uint(id)*2654435761u+uint(s)*2246822519u+uint(width);
        float a=nextValue(r);
        float red=nextValue(r), green=nextValue(r), blue=nextValue(r);
        float scale=(id%5==0) ? 64000 : (id%3==0) ? 8 : 1;
        if (s<=id%8)
        {
            accum=vec4(vec3(red,green,blue)*(a*scale),a);
            gl_FragDepth=nextValue(r);
            throughGlow.x=nextValue(r);
            throughGlow.y=id%11==0 ? nextValue(r) : 0;
            if (id%73==0 && s==1) accum.g=bad;
            if (id%89==0 && s==0) throughGlow.x=bad;
        }
    }
}
)GLSL";

GLuint program(Device& device,const std::string& fragment)
{
    GLuint name{};
    device.program(vertex,fragment,[&](GLuint id){ name=id; });
    return name; // Device owns the program until close().
}

void set(Context& gl,GLuint id,const char* uniform,GLint value)
{
    const GLint location=gl.GetUniformLocation(id,uniform);
    check(location>=0,uniform);
    gl.ProgramUniform1i(id,location,value);
}

using Half4=std::array<std::uint16_t,4>;
struct Image
{
    std::vector<Half4> current, aux;
    std::vector<unsigned char> mask;

    Image(Context& gl,const Names& ids,std::size_t count):current(count),aux(count),mask(count)
    {
        gl.GetTextureImage(ids[0],0,GL_RGBA,GL_HALF_FLOAT,GLsizei(count*sizeof(Half4)),current.data());
        gl.GetTextureImage(ids[1],0,GL_RGBA,GL_HALF_FLOAT,GLsizei(count*sizeof(Half4)),aux.data());
        gl.GetTextureImage(ids[2],0,GL_RED,GL_UNSIGNED_BYTE,GLsizei(count),mask.data());
        check(!gl.errors && glGetError()==GL_NO_ERROR,"measurement readback");
    }

    void controls() const
    {
        check(current[0]==Half4{} && mask[0]==0,"empty control");
        if (mask.size()<12) return;
        check(mask[1]==255 && aux[1][1]==0 && current[1]==Half4{},"glow alone");
        check(mask[2]==255 && aux[2][1]==0x3000,"one opaque transmission lane");
        // D24 cannot represent .5. The control checks the correct bin
        // after depth quantization and half conversion. The differential
        // below always compares the two stored half bit patterns exactly.
        const auto halfDepth=[](std::uint16_t h){ return h==0x37ff || h==0x3800; };
        check(current[3]==Half4{0x3400,0x3800,0x3a00,0x3800} &&
              aux[3][0]==0 && aux[3][1]==0x3800 && aux[3][2]==0x3a00 &&
              halfDepth(aux[3][3]),"uniform colour and transparent depth spread");
        check(current[4]==Half4{} && mask[4]==0,"NaN guards");
        check(current[5]==Half4{0x7bff,0,0x7bff,0x7bff} && aux[5][1]==0x3c00,"infinite HDR clamp");
        check(current[6]==Half4{0x3c00,0x3800,0x3400,0x3000},"last accumulation lane");
        check(halfDepth(aux[7][3]) && aux[11][3]==0x3400,"opaque depth exclusion threshold");
        check(aux[8][0]!=0 && mask[8]==255,"grain");
        check(current[10]==Half4{} && mask[10]==0,"negative clamp");
        for (auto k:{0,1,2,6,8})
            check(aux[k][3]==0,"empty, glow or colour without a depth winner");
        if (mask.size()>=15)
        {
            check(mask[12]==255 && aux[12][3]==0x3c00,"window depth zero is a winner");
            check(mask[13]==255 && aux[13][3]==0x3400,"faint winner");
            check(mask[14]==255 && aux[14][3]==0,"faint colour inside opaque tolerance");
        }
        for (const auto* image:{&current,&aux})
            for (const auto& pixel:*image)
                for (auto h:pixel) check((h&0x7c00)!=0x7c00,"nonfinite half output");
    }

    void compare(const Image& other,int width,int height) const
    {
        std::size_t colour{},auxiliary{},coverage{};
        for (std::size_t i=0;i<mask.size();++i)
        {
            const bool c=current[i]!=other.current[i], a=aux[i]!=other.aux[i], m=mask[i]!=other.mask[i];
            if ((c || a || m) && !colour && !auxiliary && !coverage)
            {
                std::cerr << "First difference at pixel " << i << " of " << width << 'x' << height;
                for (auto k:{0,1,2,3})
                    std::cerr << " aux" << k << '=' << aux[i][k] << '/' << other.aux[i][k];
                std::cerr << '\n';
            }
            colour+=c;
            auxiliary+=a;
            coverage+=m;
        }
        std::cout << width << 'x' << height << " differing pixels current=" << colour
                  << " aux=" << auxiliary << " mask=" << coverage << '\n';
        check(!colour && !auxiliary && !coverage,"viewer and Slang output bits differ");
    }
};

struct State
{
    GLint program{},vao{},active{},target{};
    std::array<GLint,4> single{},multi{},samplers{};
    explicit State(Context& gl)
    {
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&target);
        for (GLuint i=0;i<4;++i)
        {
            gl.GetIntegeri_v(GL_TEXTURE_BINDING_2D,i,&single[i]);
            gl.GetIntegeri_v(GL_TEXTURE_BINDING_2D_MULTISAMPLE,i,&multi[i]);
            gl.GetIntegeri_v(GL_SAMPLER_BINDING,i,&samplers[i]);
        }
        check(!gl.errors && glGetError()==GL_NO_ERROR,"measurement GL state");
    }
    bool operator==(const State&) const = default;
};

void exercise(Context& gl,AlphaMeasure& measurePass,GLuint seed,GLuint viewer,int width,int height)
{
    const auto storage=load<PFNGLTEXTURESTORAGE2DMULTISAMPLEPROC>("glTextureStorage2DMultisample");
    const auto active=load<PFNGLACTIVETEXTUREPROC>("glActiveTexture");
    const auto count=std::size_t(width)*height;
    GLuint vao{},fbo{};
    gl.CreateVertexArrays(1,&vao);
    gl.BindVertexArray(vao);
    gl.CreateFramebuffers(1,&fbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER,fbo);
    glViewport(0,0,width,height);
    Names input{},output{};
    gl.CreateTextures(GL_TEXTURE_2D_MULTISAMPLE,3,input.data());
    storage(input[0],8,GL_RGBA16F,width,height,GL_TRUE);
    storage(input[1],8,GL_RG16F,width,height,GL_TRUE);
    storage(input[2],8,GL_DEPTH_COMPONENT24,width,height,GL_TRUE);
    gl.NamedFramebufferTexture(fbo,outputs[0],input[0],0);
    gl.NamedFramebufferTexture(fbo,outputs[1],input[1],0);
    gl.NamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,input[2],0);
    gl.NamedFramebufferDrawBuffers(fbo,2,outputs);
    check(gl.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"8x input FBO");
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    gl.UseProgram(seed);
    set(gl,seed,"width",width);
    glDrawArrays(GL_TRIANGLES,0,3);
    glDisable(GL_DEPTH_TEST);
    gl.NamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,0,0);
    gl.CreateTextures(GL_TEXTURE_2D,1,&input[3]);
    gl.TextureStorage2D(input[3],1,GL_DEPTH_COMPONENT24,width,height);
    gl.TextureParameteri(input[3],GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    gl.TextureParameteri(input[3],GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    std::vector<float> opaque(count,.75f);
    for (std::size_t i=15;i<count;++i) opaque[i]=float((i*11939)%1024)/1024.f;
    gl.TextureSubImage2D(input[3],0,0,0,width,height,GL_DEPTH_COMPONENT,GL_FLOAT,opaque.data());

    gl.CreateTextures(GL_TEXTURE_2D,3,output.data());
    for (int i=0;i<3;++i)
    {
        gl.TextureStorage2D(output[i],1,i==2 ? GL_R8 : GL_RGBA16F,width,height);
        gl.NamedFramebufferTexture(fbo,outputs[i],output[i],0);
    }
    gl.NamedFramebufferDrawBuffers(fbo,3,outputs);
    check(gl.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"measurement FBO");
    const auto clear=[&](float value) {
        const GLfloat colour[]={value,value,value,value};
        for (int i=0;i<3;++i) gl.ClearNamedFramebufferfv(fbo,GL_COLOR,i,colour);
    };
    clear(.25f);
    for (GLuint i=0;i<4;++i) gl.BindTextureUnit(i,input[i]);
    gl.UseProgram(viewer);
    glDrawArrays(GL_TRIANGLES,0,3);
    const Image expected(gl,output,count);
    expected.controls();

    // Both texture targets can be bound simultaneously on each unit.
    // Restoring an empty target with BindTextureUnit(unit,0) alone loses
    // the other target. A comparison sampler must not affect the opaque read.
    Names sampler{};
    load<PFNGLCREATESAMPLERSPROC>("glCreateSamplers")(4,sampler.data());
    load<PFNGLSAMPLERPARAMETERIPROC>("glSamplerParameteri")(
        sampler[3],GL_TEXTURE_COMPARE_MODE,GL_COMPARE_REF_TO_TEXTURE);
    for (unsigned mode=0;mode<2;++mode)
    {
        clear(.875f);
        for (GLuint i=0;i<4;++i)
        {
            gl.BindTextureUnit(i,0);
            if (mode || i!=3) gl.BindTextureUnit(i,input[3]);
            if (mode || i==3) gl.BindTextureUnit(i,input[i%2]);
            gl.BindSampler(i,mode ? sampler[i] : 0);
        }
        gl.UseProgram(mode ? seed : 0);
        gl.BindVertexArray(mode ? vao : 0);
        active(GL_TEXTURE7);
        const State before(gl);
        measurePass.draw(input);
        check(before==State(gl),"texture, sampler, program, active unit, FBO or VAO changed");
        expected.compare(Image(gl,output,count),width,height);
    }
    active(GL_TEXTURE0);
    for (GLuint i=0;i<4;++i)
    {
        gl.BindTextureUnit(i,0);
        gl.BindSampler(i,0);
    }
    gl.UseProgram(0);
    gl.BindVertexArray(0);
    gl.BindFramebuffer(GL_FRAMEBUFFER,0);
    load<PFNGLDELETESAMPLERSPROC>("glDeleteSamplers")(4,sampler.data());
    gl.DeleteFramebuffers(1,&fbo);
    gl.DeleteVertexArrays(1,&vao);
    glDeleteTextures(4,input.data());
    glDeleteTextures(3,output.data());
}
}

int main(int argc,char** argv)
{
    try
    {
        check(argc==2,"pass the path to alphaStochasticCurrentF.glsl");
        std::ifstream source(argv[1]);
        check(source.good(),"cannot read viewer fragment shader");
        std::ostringstream fragment;
        fragment << "#version 460 core\n" << source.rdbuf();
        Context gl;
        Device device(gl,2u<<20,256u<<10,true);
        AlphaMeasure measurePass(device);
        const auto seed=program(device,lanes),viewer=program(device,fragment.str());
        set(gl,viewer,"alpha_st_accum",0);
        set(gl,viewer,"alpha_st_trans",1);
        set(gl,viewer,"alpha_st_depth",2);
        set(gl,viewer,"depthMap",3);
        set(gl,viewer,"st_samples_hw",8);
        set(gl,viewer,"st_samples",8);
        glPixelStorei(GL_PACK_ALIGNMENT,1);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDisable(GL_DITHER);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        for (auto [w,h]:{std::pair{1,1},{3,5},{64,32},{173,59},{257,129}})
            exercise(gl,measurePass,seed,viewer,w,h);
        measurePass.close();
        device.close();
        check(!gl.errors && glGetError()==GL_NO_ERROR,"GL errors at shutdown");
        std::cout << "PASS stochastic measurement, 8 lanes, both RGBA16F outputs and R8 mask bit-exact\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
