// SPDX-License-Identifier: GPL-3.0-or-later
// Native sparse storage fixture. See sparse_direct_test.py for the driver.
#include "../gl46/context_win32.h"
#include "../../../indra/newview/llshadowbacking.h"
#include <bit>
#include <fstream>
#include <set>
#include <string_view>

namespace
{
using namespace llshadowpages;
using render::gl46::Context;
using Word = std::uint32_t;
using Pixel = std::array<Word,4>;
using Image = std::vector<Pixel>;
constexpr Word side=8192, buddy=512;
constexpr Rect dense{0,0,buddy};
constexpr Word guard=llprojectorpool::kCellGuard;
constexpr auto denseBytes=std::uint64_t(buddy)*buddy*24;
static_assert(guard==16 && interior==512 && pitch==544 && slab==2176);

void check(bool ok,const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

template<class T> T load(const char* name)
{
    const auto proc=wglGetProcAddress(name);
    check(reinterpret_cast<std::uintptr_t>(proc)>3 && reinterpret_cast<std::intptr_t>(proc)!=-1,name);
    return reinterpret_cast<T>(proc);
}

// Harness shaders isolate routing. Vary depth and both tint events even
// in the guard, leave real holes, and make the next generation different.
constexpr auto vertex=R"GLSL(#version 460 core
void main() {
    vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);
    gl_Position=vec4(2.*p-1.,0.,1.);
}
)GLSL";
constexpr auto paint=R"GLSL(#version 460 core
layout(location=0) uniform int x0;
layout(location=1) uniform int y0;
layout(location=2) uniform int seed;
layout(location=3) uniform int pass;
layout(location=0) out vec4 colour;
void main() {
    ivec2 ij=ivec2(gl_FragCoord.xy)-ivec2(x0,y0);
    if (pass==0) {
        if ((ij.y+seed)%7==0) discard;
        gl_FragDepth=(ij.x+3*ij.y+seed)%11<3 ? .125 : .75;
        colour=vec4(1.);
    } else if (pass==1) {
        if ((ij.x+seed)%8>=5) discard;
        gl_FragDepth=.25;
        colour=vec4(1.,1./3.,1.,.25);
    } else {
        if ((ij.y+seed)%6>=3) discard;
        gl_FragDepth=.5;
        colour=vec4(2./3.,1.,1./3.,.5);
    }
}
)GLSL";

// Sparse residency probes only consume the residency status. Use
// texelFetch and the viewer's own lookup functions for backed images.
std::string sampler(const char* path)
{
    std::ifstream input(path);
    check(input.good(),"missing shadowStochasticUtil.glsl");
    const std::string source(std::istreambuf_iterator<char>{input},{});
    const auto body=[&](const char* signature){
        const auto start=source.find(signature);
        const auto end=source.find("\n}",start);
        check(end!=std::string::npos,"missing shadow sampler");
        return source.substr(start,end+2-start)+"\n";
    };
    return R"GLSL(#version 460 core
#extension GL_ARB_sparse_texture2 : require
layout(binding=0) uniform sampler2D depthTex;
layout(binding=1) uniform sampler2D tintTex;
#define proj_shadow_atlas depthTex
#define proj_shadow_trans_atlas tintTex
)GLSL"+body("vec4 stSpotQuadTile(")+body("vec3 stSampleTransTile(")+R"GLSL(
layout(location=0) uniform int x0;
layout(location=1) uniform int y0;
layout(location=2) uniform int width;
layout(location=3) uniform int strideX;
layout(location=4) uniform int strideY;
layout(location=0) out uvec4 data;
void main() {
    ivec2 origin=ivec2(x0,y0), pos=ivec2(gl_FragCoord.xy);
    if (strideX>0) {
        vec4 ignored;
        ivec2 p=origin+pos*ivec2(strideX,strideY);
        int z=sparseTexelFetchARB(depthTex,p,0,ignored);
        int t=sparseTexelFetchARB(tintTex,p,0,ignored);
        data=uvec4(uint(sparseTexelsResidentARB(z)),uint(sparseTexelsResidentARB(t)),0,0);
        return;
    }
    ivec2 p=origin+pos;
    vec4 raw=texelFetch(tintTex,p,0);
    // At all four borders the footprint would cross into the next tile
    // without the viewer's edge handling. Alternate two receiver depths.
    vec4 tile=vec4(origin,width,1./float(textureSize(depthTex,0).x));
    vec2 uv=(vec2(pos)+mix(vec2(.75),vec2(.25),equal(pos,ivec2(0))))/tile.z;
    bool edge=any(equal(pos,ivec2(0))) || any(equal(pos,ivec2(width-1)));
    float receiver=(pos.x&1)==0?.375:.625;
    vec4 ref;
    vec2 f;
    vec4 z=stSpotQuadTile(tile,uv,vec3(uv,receiver),vec2(0),0.,0.,edge,ref,f);
    vec4 weights=vec4((1.-f.x)*f.y,f.x*f.y,f.x*(1.-f.y),(1.-f.x)*(1.-f.y));
    float vis=dot(vec4(greaterThanEqual(z,ref)),weights);
    vec3 tr=stSampleTransTile(tile,uv,receiver,vec2(0),.01);
    data=uvec4(floatBitsToUint(texelFetch(depthTex,p,0).r),
               packUnorm2x16(raw.rg),packUnorm2x16(raw.ba),packUnorm4x8(vec4(tr,vis)));
}
)GLSL";
}

GLuint program(Context& gl,const char* fragment)
{
    GLuint p=gl.CreateProgram();
    GLchar log[2048]{};
    for (GLenum stage:{GL_VERTEX_SHADER,GL_FRAGMENT_SHADER})
    {
        GLuint shader=gl.CreateShader(stage);
        const char* text=stage==GL_VERTEX_SHADER ? vertex : fragment;
        gl.ShaderSource(shader,1,&text,nullptr);
        gl.CompileShader(shader);
        GLint ok=0;
        gl.GetShaderiv(shader,GL_COMPILE_STATUS,&ok);
        gl.GetShaderInfoLog(shader,sizeof(log),nullptr,log);
        check(ok,log);
        gl.AttachShader(p,shader);
        gl.DeleteShader(shader);
    }
    gl.LinkProgram(p);
    GLint ok=0;
    gl.GetProgramiv(p,GL_LINK_STATUS,&ok);
    gl.GetProgramInfoLog(p,sizeof(log),nullptr,log);
    check(ok,log);
    return p;
}

float depth(Word x,Word y,Word seed)
{
    if ((y+seed)%7==0) return 1.f;
    return (x+3*y+seed)%11<3 ? .125f : .75f;
}

void verify(const Image& pixels,Word size,Word seed)
{
    for (Word y=0;y<size;++y)
    for (Word x=0;x<size;++x)
    {
        const auto& value=pixels[y*size+x];
        const float z=depth(x,y,seed);
        check(value[0]==std::bit_cast<Word>(z),"wrong opaque depth or clear");
        const bool a=z>=.25f && (x+seed)%8<5;
        const bool b=z>=.5f && (y+seed)%6<3;
        check((value[1]&65535)==(b?43690u:65535u) && value[1]>>16==(a?21845u:65535u)
            && (value[2]&65535)==(b?21845u:65535u),"wrong tint or clear");
        const int expected=a?16384:b?32768:65535;
        check(std::abs(int(value[2]>>16)-expected)<=1,"wrong minimum tint depth");
        int lit=0, rgb[3]{};
        for (Word j=0;j<2;++j)
        for (Word i=0;i<2;++i)
        {
            const Word u=x?std::min(x+i,size-1):0, v=y?std::min(y+j,size-1):0;
            const int w=(i?1:3)*(j?1:3);
            const float d=depth(u,v,seed);
            if (d>.4f) lit+=w;
            const bool nearSheet=d>=.25f && (u+seed)%8<5;
            // The one-layer tint holds the product at the first event.
            const bool farSheet=d>=.5f && (v+seed)%6<3 && (nearSheet || (x&1));
            rgb[0]+=w*(farSheet?2:3);
            rgb[1]+=w*(nearSheet?1:3);
            rgb[2]+=w*(farSheet?1:3);
        }
        check(std::abs(int(value[3]>>24)-(255*lit+8)/16)<=1,"wrong depth gather");
        for (int c=0;c<3;++c)
            check(std::abs(int((value[3]>>(8*c))&255)-(85*rgb[c]+8)/16)<=1,"wrong tint lookup");
    }
}

class Trial
{
    Context& gl;
    static constexpr auto formats=std::array<GLenum,2>{GL_DEPTH_COMPONENT32F,GL_RGBA16};
    const PFNGLTEXPAGECOMMITMENTARBPROC commit=load<PFNGLTEXPAGECOMMITMENTARBPROC>("glTexPageCommitmentARB");
    const PFNGLCOPYIMAGESUBDATAPROC blit=load<PFNGLCOPYIMAGESUBDATAPROC>("glCopyImageSubData");
    const PFNGLBLENDEQUATIONSEPARATEPROC equation=load<PFNGLBLENDEQUATIONSEPARATEPROC>("glBlendEquationSeparate");
    const PFNGLBLENDFUNCSEPARATEPROC blend=load<PFNGLBLENDFUNCSEPARATEPROC>("glBlendFuncSeparate");
    Backing table;
    std::array<GLuint,5> textures{};
    std::array<GLuint,3> fb{};
    std::array<bool,4> mapped{};
    GLuint writer,reader,vao{};
    Word dx=128,dy=128;
    Word checkedPages=0, slabCopies=0, slabWrites=0, samples=0, guardSamples=0;
    std::uint64_t peak=0;

    void valid(const char* why) const
    {
        check(!gl.errors && glGetError()==GL_NO_ERROR,why);
    }

    bool map(std::size_t plane,const Rect& r,bool on)
    {
        check(r==dense || r==table.blocks[0].bounds,"unexpected region");
        if (r!=dense)
        {
            check((!table.single() || plane%2==1) && mapped[plane]!=on,"wrong plane transition");
            mapped[plane]=on;
        }
        gl.BindFramebuffer(GL_FRAMEBUFFER,0);
        glBindTexture(GL_TEXTURE_2D,textures.at(plane));
        commit(GL_TEXTURE_2D,0,r.x,r.y,0,r.size,r.size,1,on?GL_TRUE:GL_FALSE);
        glBindTexture(GL_TEXTURE_2D,0);
        valid("sparse commitment");
        return true;
    }

    void backed(const Rect& r,Word pair) const
    {
        const auto b=table.outside(r)?table.blocks[0].bounds:dense;
        check(r.x>=b.x && r.y>=b.y && r.x+r.size<=b.x+b.size && r.y+r.size<=b.y+b.size,
              "escaped target rectangle");
        check(b==dense || (mapped.at(pair) && mapped.at(pair+2)),"unbacked depth or tint");
    }

    void copy(Word src,const Rect& a,const Rect& b)
    {
        backed(a,src);
        backed(b,1-src);
        check(a.size==b.size,"copy extent");
        if (table.outside(a)) ++slabCopies;
        for (Word i:{0u,2u})
            blit(textures[src+i],GL_TEXTURE_2D,0,a.x,a.y,0,
                 textures[1-src+i],GL_TEXTURE_2D,0,b.x,b.y,0,a.size,a.size,1);
        valid("depth and tint copy");
    }

    void render(const Rect& r,Word seed)
    {
        const Word pair=table.direct(r)?1:0;
        backed(r,pair);
        if (table.outside(r)) ++slabWrites;
        gl.BindFramebuffer(GL_FRAMEBUFFER,fb[pair]);
        glEnable(GL_SCISSOR_TEST);
        glViewport(r.x,r.y,r.size,r.size);
        glScissor(r.x,r.y,r.size,r.size);
        glClearColor(1,1,1,1);
        glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        gl.UseProgram(writer);
        gl.ProgramUniform1i(writer,0,r.x);
        gl.ProgramUniform1i(writer,1,r.y);
        gl.ProgramUniform1i(writer,2,seed);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glColorMask(0,0,0,0);
        gl.ProgramUniform1i(writer,3,0);
        glDrawArrays(GL_TRIANGLES,0,3);
        glColorMask(1,1,1,1);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
        glEnable(GL_BLEND);
        equation(GL_FUNC_ADD,GL_MIN);
        blend(GL_ZERO,GL_SRC_COLOR,GL_ONE,GL_ONE);
        for (int pass:{1,2})
        {
            gl.ProgramUniform1i(writer,3,pass);
            glDrawArrays(GL_TRIANGLES,0,3);
        }
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDisable(GL_SCISSOR_TEST);
        gl.BindFramebuffer(GL_FRAMEBUFFER,0);
        valid("masked depth and blended tint");
        if (!pair) copy(0,r,r);
    }

    Image read(Word pair,const Rect& r,bool status=false)
    {
        if (!status) backed(r,pair);
        const Word w=status?r.size/dx:r.size, h=status?r.size/dy:r.size;
        check(w<=pitch && h<=pitch,"inspection buffer too small");
        gl.BindFramebuffer(GL_FRAMEBUFFER,fb[2]);
        glViewport(0,0,w,h);
        gl.BindTextureUnit(0,textures[pair]);
        gl.BindTextureUnit(1,textures[pair+2]);
        gl.UseProgram(reader);
        gl.ProgramUniform1i(reader,0,r.x);
        gl.ProgramUniform1i(reader,1,r.y);
        gl.ProgramUniform1i(reader,2,r.size);
        gl.ProgramUniform1i(reader,3,status?dx:0);
        gl.ProgramUniform1i(reader,4,status?dy:0);
        glDrawArrays(GL_TRIANGLES,0,3);
        Image image(w*h);
        glReadPixels(0,0,w,h,GL_RGBA_INTEGER,GL_UNSIGNED_INT,image.data());
        gl.BindTextureUnit(0,0);
        gl.BindTextureUnit(1,0);
        gl.BindFramebuffer(GL_FRAMEBUFFER,0);
        valid("sampled readback");
        return image;
    }

    void residency(bool active)
    {
        for (Word pair:{0u,1u})
        {
            for (auto r:{dense,table.blocks[0].bounds})
            {
                const Word expected=r==dense || (active && (pair || !table.single()));
                for (auto pixel:read(pair,r,true))
                {
                    check(pixel[0]==expected && pixel[1]==expected,"driver page status");
                    ++checkedPages;
                }
                for (auto i:{pair,pair+2}) if (r!=dense)
                    check(table.rows(i)*128==buddy*buddy+expected*slab*slab,"plane accounting");
            }
        }
        const auto bytesNow=denseBytes+(active ? bytes/(table.single()?2:1):0);
        check(table.committedBytes()==bytesNow && table.resident()==Word(active),"total accounting");
        peak=std::max(peak,bytesNow);
    }

public:
    Trial(Context& context,bool single,const std::string& sample):
        gl(context),table(side,buddy,denseBytes+bytes,single)
    {
        check(table.blocks.size()==1,"unexpected physical pool");
        check(!table.direct(dense),"buddy must retain staging");
        glDisable(GL_DITHER);
        writer=program(gl,paint);
        reader=program(gl,sample.c_str());
        gl.CreateVertexArrays(1,&vao);
        gl.BindVertexArray(vao);
        gl.CreateTextures(GL_TEXTURE_2D,GLuint(textures.size()),textures.data());
        gl.CreateFramebuffers(GLuint(fb.size()),fb.data());
        for (Word i=0;i<4;++i)
        {
            const auto format=formats[i/2];
            GLint x=0,y=0;
            gl.GetInternalformativ(GL_TEXTURE_2D,format,GL_VIRTUAL_PAGE_SIZE_X_ARB,1,&x);
            gl.GetInternalformativ(GL_TEXTURE_2D,format,GL_VIRTUAL_PAGE_SIZE_Y_ARB,1,&y);
            check(x>0 && y>0 && 128%x==0 && 128%y==0,"unsupported sparse page geometry");
            dx=std::min(dx,Word(x));
            dy=std::min(dy,Word(y));
            const GLuint t=textures[i];
            glBindTexture(GL_TEXTURE_2D,t);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_SPARSE_ARB,GL_TRUE);
            GLint value=0;
            glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_SPARSE_ARB,&value);
            check(value==GL_TRUE,"refuse dense storage");
            gl.TextureStorage2D(t,1,format,side,side);
            glGetTexParameteriv(GL_TEXTURE_2D,GL_NUM_SPARSE_LEVELS_ARB,&value);
            check(value==1,"unexpected mip tail");
            const auto filter=i<2?GL_NEAREST:GL_LINEAR;
            gl.TextureParameteri(t,GL_TEXTURE_MAG_FILTER,filter);
            gl.TextureParameteri(t,GL_TEXTURE_MIN_FILTER,filter);
            gl.TextureParameteri(t,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
            gl.TextureParameteri(t,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            gl.TextureParameteri(t,GL_TEXTURE_MAX_LEVEL,0);
            map(i,dense,true);
            gl.NamedFramebufferTexture(fb[i%2],i<2?GL_DEPTH_ATTACHMENT:GL_COLOR_ATTACHMENT0,t,0);
        }
        gl.TextureStorage2D(textures.back(),1,GL_RGBA32UI,pitch,pitch);
        gl.NamedFramebufferTexture(fb[2],GL_COLOR_ATTACHMENT0,textures.back(),0);
        for (GLuint f:fb)
            check(gl.CheckNamedFramebufferStatus(f,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"incomplete FBO");
        valid("initialization");
    }

    ~Trial()
    {
        gl.UseProgram(0);
        gl.DeleteProgram(reader);
        gl.DeleteProgram(writer);
        gl.DeleteFramebuffers(GLsizei(fb.size()),fb.data());
        glDeleteTextures(GLsizei(textures.size()),textures.data());
        gl.DeleteVertexArrays(1,&vao);
    }

    void exercise(std::vector<Image>& reference)
    {
        const auto commitSlab=[&](const Rect& r,bool on){
            return table.changeSlab(r,on,[&](std::size_t plane,const Rect& rect,bool enable){
                return map(plane,rect,enable);
            });
        };
        std::size_t index=0;
        const auto inspect=[&](const Rect& r,Word seed){
            Image image=read(1,r);
            verify(image,r.size,seed);
            if (r.size==pitch) guardSamples+=pitch*pitch-interior*interior;
            samples+=r.size*r.size;
            if (table.single()) check(image==reference.at(index),"direct vs copied result");
            else reference.push_back(std::move(image));
            ++index;
        };
        residency(false);
        // Keep both copies in the buddy even in single mode. Repack by
        // moving one S tile into L, then publish the whole buddy back to S.
        render(dense,11);
        const Rect src{0,0,256},dst{256,256,256};
        copy(0,src,dst);
        copy(1,dense,dense);
        inspect(dst,11);
        check(read(0,dense)==read(1,dense),"dense repack");
        const auto kept=read(0,dense);
        Group old{};
        for (Word round=0;round<2;++round)
        {
            Group faces{};
            check(table.take(6,guard,faces,commitSlab),"allocate cube");
            check(!round || faces==old,"expected recommit at original addresses");
            old=faces;
            residency(true);
            const Word first=1+round*7;
            for (Word i=0;i<6;++i) render(faces[i],first+i);
            for (Word i=0;i<6;++i) inspect(faces[i],first+i);
            render(faces[1],first+6);
            for (Word i=0;i<6;++i) inspect(faces[i],first+(i==1?6:i));
            for (Word i=1;i<6;++i) check(table.give(faces[i]),"release face");
            table.trim(commitSlab);
            residency(true);
            inspect(faces[0],first);
            check(table.give(faces[0]),"release final face");
            table.trim(commitSlab);
            residency(false);
            check(read(0,dense)==kept && read(1,dense)==kept,"buddy lost after slab release");
        }
        check(index==reference.size() && slabWrites==14 && slabCopies==(table.single()?0u:14u),
              "unexpected path coverage");
        std::cout << samples << ' ' << guardSamples << ' ' << checkedPages << ' '
                  << slabWrites << ' ' << slabCopies << ' ' << peak << ' ' << dx << ' ' << dy << '\n';
    }
};
}

int main(int argc,char** argv)
try
{
    check(argc==2,"pass shadowStochasticUtil.glsl as the sole argument");
    const std::string sample=sampler(argv[1]);
    Context gl;
    const auto getString=load<PFNGLGETSTRINGIPROC>("glGetStringi");
    GLint count=0;
    glGetIntegerv(GL_NUM_EXTENSIONS,&count);
    std::set<std::string_view> names;
    for (GLint i=0;i<count;++i)
        names.emplace(reinterpret_cast<const char*>(getString(GL_EXTENSIONS,i)));
    check(names.contains("GL_ARB_sparse_texture") && names.contains("GL_ARB_sparse_texture2"),
          "sparse storage and residency query extensions required");
    std::cout << glGetString(GL_RENDERER) << '\n' << glGetString(GL_VERSION) << '\n';
    std::vector<Image> reference;
    for (bool single:{false,true})
    {
        Trial(gl,single,sample).exercise(reference);
        check(!gl.errors && glGetError()==GL_NO_ERROR,"GL error on release");
    }
    return 0;
}
catch (const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
