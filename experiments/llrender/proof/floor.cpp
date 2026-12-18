// SPDX-License-Identifier: GPL-3.0-or-later
// GL depth + blended coverage probe. The optional comparison treats external
// vertex programs as test subjects. The analytic path has no viewer inputs.
#include "device.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace {
using Vec = std::array<float, 4>;
using Rows = std::array<Vec, 12>;
static_assert(sizeof(Rows) == 192);
constexpr int width = 384, height = 256, w = 128, h = 80;
constexpr int x0 = (width-w)/2, y0 = (height-h)/2;
constexpr float altitude = 3576.234375f;
constexpr float nearD = 0.1f, farD = 256.0f;

Rows matrices(float xy, float z, int pitch, int yaw, bool reverse) {
    const double p = pitch*std::numbers::pi/180, a = yaw*std::numbers::pi/180;
    const auto c = std::cos(a), s = std::sin(a), cp = std::cos(p), sp = std::sin(p);
    auto row = [&](double x, double y, double v, double offset) {
        return Vec{float(x), float(y), float(v), float(offset-(x+y)*xy-v*z)};
    };
    Rows m{};
    m[0] = row(c,-s,0,0);
    m[1] = row(s*sp,c*sp,cp,0);
    m[2] = row(-s*cp,-c*cp,sp,-7.25);
    m[3][3] = 1;
    const float scale = std::sqrt(3.f);
    m[4][0] = scale*height/width;
    m[5][1] = scale;
    m[6][2] = (reverse ? nearD : -(farD+nearD))/(farD-nearD);
    m[6][3] = (reverse ? 1.f : -2.f)*farD*nearD/(farD-nearD);
    m[7][2] = -1;
    for (int i=0; i<4; ++i)
        for (int j=0; j<4; ++j)
            for (int k=0; k<4; ++k)
                m[8+i][j] += m[4+i][k]*m[k][j];
    return m;
}

std::vector<Vec> mesh(float xy, float z) {
    std::vector<Vec> vertices;
    auto plane = [&](int nx, int ny, float level) {
        for (int y=0; y<ny; ++y)
            for (int x=0; x<nx; ++x)
                for (int corner : {0,1,3, 0,3,2}) {
                    float u = float(x+(corner&1))/nx-0.5f;
                    float v = float(y+(corner>>1))/ny-0.5f;
                    vertices.push_back({xy+30.5f*u, xy+49.f*v, level, 1.f});
                }
    };
    // One large quad over 500 smaller ones. Heights use exact binary steps.
    plane(20,25,z);
    for (int gap : {-4,0,1,4,16})
        plane(1,1,z+gap/4096.f);
    return vertices;
}

using Codes = std::array<std::uint32_t, w*h>;
void readDepth(Codes& codes, bool reverse) {
    // Positive D32F bit patterns are monotonic. D24 is returned normalized
    // to 32 bits. Retain the high 24 bits for depth-code distances.
    if (reverse) {
        std::array<float, w*h> values{};
        glReadPixels(x0,y0,w,h,GL_DEPTH_COMPONENT,GL_FLOAT,values.data());
        for (size_t i=0; i<codes.size(); ++i)
            codes[i] = std::bit_cast<std::uint32_t>(values[i]);
    } else {
        glReadPixels(x0,y0,w,h,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,codes.data());
        for (auto& code : codes) code >>= 8;
    }
}

struct Trial { std::string name; GLuint base, tint; float xy, z; bool reverse; };

void setMatrices(Device& d, GLuint program, const Rows& rows) {
    GLint view = d.GetUniformLocation(program,"modelview_matrix");
    GLint projection = d.GetUniformLocation(program,"projection_matrix");
    GLint product = d.GetUniformLocation(program,"modelview_projection_matrix");
    require((view>=0 && projection>=0) || product>=0, "missing position transform");
    // Test input is row-major. The GL uniforms have column-vector semantics.
    if (view>=0) d.ProgramUniformMatrix4fv(program,view,1,GL_TRUE,rows[0].data());
    if (projection>=0) d.ProgramUniformMatrix4fv(program,projection,1,GL_TRUE,rows[4].data());
    if (product>=0) d.ProgramUniformMatrix4fv(program,product,1,GL_TRUE,rows[8].data());
}

void sample(Device& d, std::ofstream& out, const Trial& trial, int pitch, int yaw) {
    const bool reverse = trial.reverse;
    constexpr int tiles = 20*25*6;
    Codes floor{}, sheet{};
    std::array<unsigned char, w*h> color{};
    int index = 0;
    for (int gap : {-4,0,1,4,16}) {
        const int start = tiles + 6*index++;
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_ALWAYS);
        glDisable(GL_BLEND);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        d.UseProgram(trial.base);
        glDrawArrays(GL_TRIANGLES, 0, tiles);
        readDepth(floor,reverse);

        glDepthFunc(reverse ? GL_GEQUAL : GL_LEQUAL);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        d.UseProgram(trial.tint);
        glDrawArrays(GL_TRIANGLES,start,6);
        glReadPixels(x0,y0,w,h,GL_RED,GL_UNSIGNED_BYTE,color.data());
        if (gap == 4 && yaw == 23 && (pitch == 55 || pitch == 58 || pitch == 68)) {
            std::ofstream mask(trial.name+"-"+std::to_string(pitch)+".pgm",std::ios::binary);
            mask << "P5\n" << w << " " << h << "\n255\n";
            for (int y=h-1; y>=0; --y)
                mask.write(reinterpret_cast<const char*>(color.data()+y*w),w);
            mask.close();
            require(bool(mask), "write tint mask");
        }

        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_ALWAYS);
        glClear(GL_DEPTH_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES,start,6);
        readDepth(sheet,reverse);
        int rejected = 0, disagreements = 0, lo = 0, hi = 0;
        for (size_t i=0; i<floor.size(); ++i) {
            const auto one = reverse ? std::bit_cast<std::uint32_t>(1.0f) : 0xffffffu;
            require(floor[i] && sheet[i] && floor[i] < one && sheet[i] < one,
                    "depth missing or outside test range");
            require(color[i] == 255 || color[i] == 127 || color[i] == 128, "unexpected tint");
            const int delta = (int(sheet[i])-int(floor[i]))*(reverse ? -1 : 1);
            if (i==0) lo = hi = delta;
            lo = std::min(lo,delta);
            hi = std::max(hi,delta);
            rejected += color[i] == 255;
            disagreements += (color[i] == 255) != (delta > 0);
        }
        out << trial.name << ',' << pitch << ',' << yaw << ',' << gap << ',' << w*h << ','
            << rejected << ',' << lo << ',' << hi << ',' << disagreements << '\n';
    }
}
} // namespace

int main(int argc, char** argv) try {
    Device d;
    const bool compare = argc==2 && std::string(argv[1])=="--compare";
    require(argc==1 || compare, "expected no arguments or --compare");
    std::vector<Trial> trials;
    std::vector<GLuint> programs;
    auto link = [&](const std::string& path, const char* position = nullptr) {
        GLuint program = d.link({{GL_VERTEX_SHADER,path.c_str()},{GL_FRAGMENT_SHADER,"overlay.glsl"}},position);
        programs.push_back(program);
        return program;
    };
    if (compare) {
        for (std::string prefix : {"oracle-", "m1-"}) {
            const auto opaque = link(prefix+"pbropaqueV.glsl","position");
            for (std::string name : {"pbralphaV", "alphaV", "materialV"}) {
                const auto tint = link(prefix+name+".glsl","position");
                trials.push_back({prefix+name,opaque,tint,128,altitude,false});
            }
        }
    } else {
        const auto a = link("combined.glsl"), b = link("separated.glsl");
        trials = {{"low",a,a,128,0,false}, {"high",a,a,128,altitude,false},
                  {"separated",b,b,128,altitude,false}, {"relative",b,b,0,0,false},
                  {"reversed",b,b,0,0,true}};
    }
    GLuint fbo{}, vao{}, textures[3]{};
    d.CreateTextures(GL_TEXTURE_2D_ARRAY,3,textures);
    d.TextureStorage3D(textures[0],1,GL_R8,width,height,1);
    d.TextureStorage3D(textures[1],1,GL_DEPTH_COMPONENT24,width,height,1);
    d.TextureStorage3D(textures[2],1,GL_DEPTH_COMPONENT32F,width,height,1);
    d.CreateFramebuffers(1,&fbo);
    d.NamedFramebufferTextureLayer(fbo,GL_COLOR_ATTACHMENT0,textures[0],0,0);
    d.NamedFramebufferDrawBuffer(fbo,GL_COLOR_ATTACHMENT0);
    d.NamedFramebufferReadBuffer(fbo,GL_COLOR_ATTACHMENT0);
    d.BindFramebuffer(GL_FRAMEBUFFER,fbo);
    d.CreateVertexArrays(1,&vao);
    d.VertexArrayAttribFormat(vao,0,4,GL_FLOAT,GL_FALSE,0);
    d.VertexArrayAttribBinding(vao,0,0);
    d.EnableVertexArrayAttrib(vao,0);
    d.BindVertexArray(vao);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_DITHER);
    glBlendFunc(GL_ZERO,GL_ONE_MINUS_SRC_ALPHA);
    glViewport(0,0,width,height);
    glClearDepth(0);
    std::ofstream out(compare ? "floor-vertices.csv" : "floor.csv", std::ios::binary);
    out << "mode,pitch,yaw,gap_4096,pixels,rejected,min_delta,max_delta,disagreements\n";
    for (const auto& mode : trials) {
        d.ClipControl(GL_LOWER_LEFT,mode.reverse ? GL_ZERO_TO_ONE : GL_NEGATIVE_ONE_TO_ONE);
        d.NamedFramebufferTextureLayer(fbo,GL_DEPTH_ATTACHMENT,textures[mode.reverse ? 2 : 1],0,0);
        require(d.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"incomplete FBO");
        const auto vertices = mesh(mode.xy,mode.z);
        GLuint buffer{};
        d.CreateBuffers(1,&buffer);
        d.NamedBufferStorage(buffer,vertices.size()*sizeof(Vec),vertices.data(),0);
        d.VertexArrayVertexBuffer(vao,0,buffer,0,sizeof(Vec));
        for (int yaw : {0,23,61}) {
            for (int pitch : {20,35,45,55,58,68,75,85}) {
                const auto rows = matrices(mode.xy,mode.z,pitch,yaw,mode.reverse);
                GLuint transform{};
                if (compare) {
                    setMatrices(d,mode.base,rows);
                    setMatrices(d,mode.tint,rows);
                } else {
                    d.CreateBuffers(1,&transform);
                    d.NamedBufferStorage(transform,sizeof(rows),rows.data(),0);
                    d.BindBufferBase(GL_SHADER_STORAGE_BUFFER,0,transform);
                }
                sample(d,out,mode,pitch,yaw);
                if (transform) d.DeleteBuffers(1,&transform);
            }
        }
        d.DeleteBuffers(1,&buffer);
    }
    out.close();
    require(bool(out), "write measurements");
    d.UseProgram(0);
    for (auto program : programs) d.DeleteProgram(program);
    d.DeleteFramebuffers(1,&fbo);
    d.DeleteVertexArrays(1,&vao);
    glDeleteTextures(3,textures);
    require(!d.errors && glGetError()==GL_NO_ERROR,"GL debug or API error");
    return 0;
} catch(const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
