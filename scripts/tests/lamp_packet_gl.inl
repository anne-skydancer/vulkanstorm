// SPDX-License-Identifier: GPL-3.0-or-later
// Included by point_shadow_gl.cpp after loading its private GL surface.
// Exercise the same independently compiled fragment objects as the viewer.
// Only the G-buffer, atmosphere and geometric-normal inputs are synthetic.
static GLuint lampProgram(bool packet, bool spot, bool screen, bool handles=false)
{
    const std::string header=R"GLSL(#version 460
#define PROJECTOR_SHADOW_POOL 1
#define SHADOW_BIAS_TEXELS 1.0
#define SHADOW_NORMAL_OFFSET_TEXELS 1.0
#define SHADOW_PLANE_BIAS_MAX_TEXELS 8.0
#define GBUFFER_FLAG_HAS_PBR 0.67
#define GET_GBUFFER_FLAG(data, flag) (abs(data-flag)<0.1)
struct GBufferInfo { vec4 albedo; vec4 specular; vec3 normal; vec4 emissive; float gbufferFlag; float envIntensity; };
)GLSL";
    const std::string scene=R"GLSL(
GBufferInfo getGBuffer(vec2 pixel)
{
    return GBufferInfo(vec4(.7,.5,.4,1), vec4(.25,.55,.3,.2), vec3(0,0,1), vec4(0),
                       pixel.x<.5 ? GBUFFER_FLAG_HAS_PBR : .34, .15);
}
vec3 shadowNormalOffsetPos(vec3 pos,vec3 n,float s,float texel) { return pos; }
vec3 shadowReceiverGeometry(vec2 tc,vec3 p,vec3 n,vec3 l,out float s) { s=0; return n; }
vec3 atmosFragLightingLinear(vec3 light,vec3 additive,vec3 atten) { return light; }
vec4 decodeNormal(vec4 n) { return n; }
)GLSL";
    const GLuint result=glCreateProgram();
    const auto add=[&](const char* path,GLenum stage,bool direct=false) {
        std::string text=header;
        if (spot && screen) text+="#define MULTI_SPOTLIGHT 1\n";
        if (direct)
        {
            text+="#define sampleProjectorShadow sampleLampWithContact\n";
            if (packet) text+="#define PACKET_LAMP 1\n";
        }
        if (path)
        {
            std::ifstream source(path);
            require(source.good(),path);
            text.append(std::istreambuf_iterator<char>(source),{});
            const auto attr=text.find("in vec3 position;");
            if (stage==GL_VERTEX_SHADER && attr!=std::string::npos) text.insert(attr,"layout(location=0) ");
        }
        else
        {
            text+=scene;
            if (handles) text+=R"GLSL(
flat in int lampOffset;
float lampTintAt(int cell);
layout(location=0) out vec4 testColour;
void main()
{
    if (int(gl_FragCoord.y) != lampOffset/44) discard;
    testColour = vec4(lampTintAt(int(gl_FragCoord.x)%16),0,0,1);
}
)GLSL";
        }
        const GLchar* code=text.c_str();
        GLuint shader=glCreateShader(stage);
        glShaderSource(shader,1,&code,nullptr);
        glCompileShader(shader);
        GLint ok=0;
        glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
        if (!ok)
        {
            char log[4096]{};
            glGetShaderInfoLog(shader,sizeof(log),nullptr,log);
            throw std::runtime_error(std::string(path ? path : "scene")+": "+log);
        }
        glAttachShader(result,shader);
        glDeleteShader(shader);
    };
    add(packet ? "packetLightV" : spot ? (screen ? "multiPointLightV" : "pointLightV") : "proxyPointV",GL_VERTEX_SHADER);
    if (!handles)
    {
        add(packet ? (spot ? "packetSpotF" : "packetPointF") : (spot ? "spotLightF" : "proxyPointF"),GL_FRAGMENT_SHADER,true);
        add("lampContactF",GL_FRAGMENT_SHADER,true);
    }
    add(packet ? "packetLampF" : "proxyLampF",GL_FRAGMENT_SHADER);
    add("deferredUtil",GL_FRAGMENT_SHADER);
    add("srgbF",GL_FRAGMENT_SHADER);
    add(nullptr,GL_FRAGMENT_SHADER);
    glLinkProgram(result);
    GLint ok=0;
    glGetProgramiv(result,GL_LINK_STATUS,&ok);
    if (!ok)
    {
        char log[4096]{};
        glGetProgramInfoLog(result,sizeof(log),nullptr,log);
        throw std::runtime_error(log);
    }
    return result;
}

static constexpr std::uint16_t fans[]={
#include "fans.inl"
};

static void aimCubeFace(float* matrix,int face)
{
    matrix[0]=matrix[5]=matrix[10]=matrix[15]=1;
    if (face==5) matrix[0]=matrix[10]=-1;
    else if (face)
    {
        const int axis=(face-1)/2;
        matrix[5*axis]=matrix[10]=0;
        matrix[4*axis+2]=face%2 ? 1.f : -1.f;
        matrix[8+axis]=-matrix[4*axis+2];
    }
}

static void configureLamp(lllamp::Light lamp,unsigned i,bool spot,bool screen,bool posed)
{
    auto& d=lamp.data;
    const float radius=3.8f+.05f*float(i%7);
    d.center={float(int(i%5)-2)*.07f,float(int(i%7)-3)*.06f,.1f,screen ? -radius : radius};
    d.colour={.03f+.01f*float(i%9),.09f-.005f*float(i%11),.04f+.01f*float(i%5),.05f*float(i%6)};
    d.fan=lllamp::packFan(fans+8*(i%8));
    d.projection[0]=.5f+.01f*float(i%5);
    d.projection[5]=.5f;
    d.projection[8]=d.projection[9]=-.5f;
    d.projection[10]=-10.f/9.95f;
    d.projection[11]=-1;
    d.projection[14]=-.5f/9.95f;
    d.aperture={d.center[0],d.center[1],0.f,4.f};
    d.plane={0,0,-.05f,.05f};
    d.normal={0,0,-1,.1f*float(i%4)};
    d.image={3.f,.1f*float(i%4),0,0};
    if (!posed || i%11==10) return;
    d.shadow=1.f;
    d.emitter=.01f;
    d.tile={0,0,544,1.f/544};
    // Alternate disjoint and overlapping footprints. Six visible point
    // faces must draw on their own when a preceding lamp owns any layer.
    constexpr unsigned masks[]={1,5,63,0,13,51,1,1,17,2,0,1,1};
    const bool wide=spot && i%4>=2;
    const auto mask=wide ? (i%2 ? 25u : 31u) : masks[i%std::size(masks)];
    lamp.casters.mask=spot && !wide ? (mask&1) : mask;
    if (spot && !wide)
    {
        std::copy_n(d.projection,16,d.matrix);
        if (i%2)
        {
            d.grid={4,4,16,1};
            d.tile[2]=0;
            for (int j=0;j<16;++j) { d.cells[4*j+2]=544; d.cells[4*j+3]=512; }
        }
        else d.grid={1,1,0,1};
    }
    else
    {
        // Aim the receiver at the highest active face. All six logical
        // faces must read the compact route, even with holes in the mask.
        int face=0;
        for (int j=1;j<6;++j) if (mask & (1u<<j)) face=j;
        aimCubeFace(d.matrix,face);
        d.grid={-1,.05f,10,16};
        for (int j=0;j<6;++j) if (!wide || (mask & (1u<<j)))
        {
            d.cells[4*j+2]=544;
            d.cells[4*j+3]=512;
        }
    }
    for (unsigned j=0;j<6;++j)
    {
        const float x=.08f*float(int((i+j)%7)-3);
        lamp.casters.views[j]={{x,0,0},{1,0,0},{0,1,0},{0,0,-1},.05f,10,1,1};
    }
}

// Submit the completed frame before the test's blocking read. On WSLg
// Mesa D3D12 the implicit flush can stall even with the reference shaders.
// Keep separate read and draw bindings for the state-restoration assertions.
static void readLampTarget(GLuint fbo, int w, int h, GLenum format, void* pixels)
{
    glFlush();
    GLint saved=0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&saved);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,fbo);
    glReadPixels(0,0,w,h,format,GL_FLOAT,pixels);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,GLuint(saved));
}

#include "lamp_controls_gl.inl"

static void testPackets(Pass& subject)
{
    const Positions tri{{-.38f,-.5f,-2},{.2f,-.5f,-2},{-.2f,.45f,-2}};
    struct Caster { const Positions* avatar; bool own; };
    const Caster casters[]={{&tri,true}};
    subject.prepare(1,casters);
    require(!subject.ranges.empty(),"missing self shadow");
    constexpr int w=64,h=48;
    constexpr float identity[]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    constexpr float mvp[]={.125f,0,0,0, 0,.125f,0,0, 0,0,-.125f,0, 0,0,0,1};
    constexpr float eye[]={.7f,0,0,0, 0,.7f,0,0, 0,0,5.4f,0, 0,0,0,1};
    constexpr float projection[]={1.f/.7f,0,0,0, 0,1.f/.7f,0,0, 0,0,1.f/5.4f,0, 0,0,0,1};
    constexpr float flat[]={-1,1,0, -1,-3,0, 3,1,0};
    float box[24]{};
    for (unsigned i=0;i<8;i++) for(unsigned j=0;j<3;j++) box[3*i+j]=(i&(4u>>j)) ? 1.f : -1.f;
    GLuint fbo,vao,vbo[2],tex[6];
    glCreateFramebuffers(1,&fbo);
    glCreateVertexArrays(1,&vao);
    glCreateBuffers(2,vbo);
    glNamedBufferData(vbo[1],sizeof(fans),fans,GL_STATIC_DRAW);
    glVertexArrayElementBuffer(vao,vbo[1]);
    glVertexArrayVertexBuffer(vao,0,vbo[0],0,3*sizeof(float));
    glEnableVertexArrayAttrib(vao,0);
    glVertexArrayAttribFormat(vao,0,3,GL_FLOAT,GL_FALSE,0);
    glVertexArrayAttribBinding(vao,0,0);
    glCreateTextures(GL_TEXTURE_2D,6,tex);
    glTextureStorage2D(tex[0],1,GL_RGBA32F,w,h);
    glTextureStorage2D(tex[5],1,GL_DEPTH_COMPONENT32F,w,h);
    const float sceneDepth=.5f;
    glClearTexImage(tex[5],0,GL_DEPTH_COMPONENT,GL_FLOAT,&sceneDepth);
    glNamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,tex[0],0);
    glNamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,tex[5],0);
    require(glCheckNamedFramebufferStatus(fbo,GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"packet target");
    const float inputs[][4]={{.25f,0,0,0},{1,1,1,1},{.8f,.55f,.5f,1},{.3f,.6f,.85f,.85f}};
    for (unsigned i=1;i<=4;i++)
    {
        const int side=i==2 ? 544 : 8;
        glTextureStorage2D(tex[i],1,GL_RGBA32F,side,side);
        glClearTexImage(tex[i],0,GL_RGBA,GL_FLOAT,inputs[i-1]);
        glBindTextureUnit(i,tex[i]);
    }
    glBindVertexArray(vao);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
    for (auto s:GLState::switches) glDisable(s);
    glEnable(GL_CULL_FACE);
    glDepthRange(0,1);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnablei(GL_BLEND,0);
    glBlendEquationi(0,GL_FUNC_ADD);
    glBlendFunc(GL_ONE,GL_ONE);
    glColorMaski(0,GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    glViewport(0,0,w,h);
    for (bool spot:{false,true}) for (bool screen:{false,true})
    {
        if (screen) glDisable(GL_DEPTH_TEST);
        else glEnable(GL_DEPTH_TEST);
        const GLuint scalar=lampProgram(false,spot,screen);
        const GLuint batched=lampProgram(true,spot,screen);
        glNamedBufferData(vbo[0],screen ? sizeof(flat) : sizeof(box),screen ? flat : box,GL_STATIC_DRAW);
        const auto run=[&](bool batch,bool posed,bool stale=false) {
            subject.frame=stale ? 0 : 1;
            const unsigned total=posed ? 29 : 305;
            const GLuint program=batch ? batched : scalar;
            glUseProgram(program);
            const auto loc=[&](const char* name){ return glGetUniformLocation(program,name); };
            const auto matrix=[&](const char* name,const float* m){
                glProgramUniformMatrix4fv(program,loc(name),1,GL_FALSE,m);
            };
            matrix("modelview_matrix",identity);
            matrix("modelview_projection_matrix",mvp);
            matrix("inv_proj",eye);
            matrix("projection_matrix",projection);
            glProgramUniform1i(program,loc("depthMap"),1);
            glProgramUniform1i(program,loc("lightFunc"),2);
            glProgramUniform1i(program,loc("proj_shadow_atlas"),2);
            glProgramUniform1i(program,loc("projectionMap"),3);
            const auto packed=loc("lampData[0]");
            require((packed>=0)==batch && loc("proj_shadow_atlas")>=0,"wrong lamp program");
            const float blank[4]{};
            glClearBufferfv(GL_COLOR,0,blank);
            const auto prior=state();
            draws.clear();
            lllamp::Packet packet;
            LLViewerTexture cookies[]={{tex[3]},{tex[4]}};
            const auto send=[&](lllamp::Packet& p) {
                if (p.image) glBindTextureUnit(3,p.image->name);
                subject.submit(program,packed,p,screen);
            };
            for (unsigned i=0;i<total;++i)
            {
                const auto cookie=cookies+((i/13)%2);
                auto lamp=packet.append(spot ? cookie : nullptr,send);
                if (spot && !batch) glBindTextureUnit(3,cookie->name);
                configureLamp(lamp,i,spot,screen,posed);
                if (batch) continue;
                const auto& d=lamp.data;
                const auto& v=lamp.casters;
                subject.reset(program);
                subject.publish(program,v.views,v.mask);
                glProgramUniform3fv(program,loc("center"),1,d.center.data());
                glProgramUniform1f(program,loc("size"),spot ? std::abs(d.center[3]) : d.center[3]);
                glProgramUniform3fv(program,loc("color"),1,d.colour.data());
                glProgramUniform1f(program,loc("falloff"),d.colour[3]);
                glProgramUniform1i(program,loc("proj_shadow_idx"),d.shadow ? 0 : -1);
                matrix("proj_shadow_matrix",d.matrix);
                glProgramUniform3fv(program,loc("proj_shadow_origin"),1,d.origin);
                glProgramUniform2f(program,loc("proj_shadow_light_size"),d.emitter,d.emitter);
                glProgramUniform4fv(program,loc("proj_shadow_cells[0]"),16,d.cells);
                glProgramUniform4fv(program,loc("proj_shadow_grid"),1,d.grid.data());
                glProgramUniform4fv(program,loc("proj_shadow_tile"),1,d.tile.data());
                if (spot)
                {
                    matrix("proj_mat",d.projection);
                    glProgramUniform3fv(program,loc("proj_origin"),1,d.aperture.data());
                    glProgramUniform3fv(program,loc("proj_p"),1,d.plane.data());
                    glProgramUniform3fv(program,loc("proj_n"),1,d.normal.data());
                    glProgramUniform1f(program,loc("proj_range"),d.aperture[3]);
                    glProgramUniform1f(program,loc("proj_focus"),d.normal[3]);
                    glProgramUniform1f(program,loc("proj_lod"),d.image[0]);
                    glProgramUniform1f(program,loc("proj_ambiance"),d.image[1]);
                }
                if (screen) glDrawArrays(GL_TRIANGLES,0,3);
                else glDrawElements(GL_TRIANGLE_FAN,8,GL_UNSIGNED_SHORT,reinterpret_cast<void*>(std::uintptr_t(16)*(i%8)));
                packet.count=0;
            }
            packet.flush(send);
            subject.restore();
            require(prior==state(),"packet changed GL state");
            if (batch)
            {
                unsigned lamps=0;
                for (auto n:draws)
                {
                    require(n>0 && n<=8,"draw bounds");
                    lamps+=unsigned(n);
                }
                require(lamps==total && draws.size()<total,"dropped or duplicated lamps");
                if (!posed && !spot) require(draws.size()==39 && draws.back()==1,"305-light tail");
                if (!posed && spot) require(draws.size()==47,"cookie split");
                if (posed && !spot && !stale && !subject.ranges.empty())
                    require(draws.size()>=2 && draws[0]==2 && draws[1]==2,"six-layer split");
            }
            std::vector<float> pixels(4*w*h);
            readLampTarget(fbo,w,h,GL_RGBA,pixels.data());
            require(!glGetError(),"lamp readback");
            return pixels;
        };
        for (bool posed:{false,true})
        {
            const auto reference=run(false,posed);
            const auto result=run(true,posed);
            float peak=0,delta=0;
            for (size_t j=0;j<reference.size();++j)
            {
                require(std::isfinite(reference[j]) && std::isfinite(result[j]),"non-finite lamp");
                peak=std::max(peak,reference[j]);
                delta=std::max(delta,std::abs(reference[j]-result[j]));
            }
            std::cout<<"packet spot="<<spot<<" screen="<<screen<<" posed="<<posed<<" draws="<<draws.size()
                     <<" peak="<<peak<<" max delta="<<delta<<"\n";
            require(peak>0 && delta<1e-5f,"packet differs from direct lights");
            if (posed)
            {
                // Poisoned layers from the last submission must never be
                // sampled when no posed geometry is current for this frame.
                const auto noSelf=run(false,true,true);
                const auto stale=run(true,true,true);
                const auto savedRanges=subject.ranges;
                subject.ranges.clear();
                const auto empty=run(true,true);
                subject.ranges=savedRanges;
                float shadow=0;
                for (size_t j=0;j<stale.size();++j)
                {
                    require(std::abs(noSelf[j]-stale[j])<1e-5f,"stale frame reused");
                    require(std::abs(noSelf[j]-empty[j])<1e-5f,"empty pose reused an old layer");
                    shadow=std::max(shadow,noSelf[j]-result[j]);
                }
                require(shadow>1e-4f,"self shadow had no observable effect");
                std::cout<<"stale cleared, self shadow delta="<<shadow<<"\n";
            }
        }
        if (screen && !spot) testLampControls(subject,batched,fbo,w,h);
        glDeleteProgram(scalar);
        glDeleteProgram(batched);
    }
    subject.frame=1;
    // Read every transmission slot via the receiver's actual indexed
    // accessor, including zeros and the last permitted directory handle.
    const GLuint handles=lampProgram(true,false,true,true);
    glUseProgram(handles);
    glNamedBufferData(vbo[0],sizeof(flat),flat,GL_STATIC_DRAW);
    const float blank[4]{};
    glClearBufferfv(GL_COLOR,0,blank);
    const auto value=[](unsigned row,unsigned cell) { return float((row*16+cell)*2047/127); };
    lllamp::Packet packet;
    for (unsigned i=0;i<8;i++)
    {
        auto lamp=packet.append(nullptr,[](auto&){ require(false,"early split"); });
        lamp.data.center[3]=-1;
        for (unsigned j=0;j<16;j++) lamp.data.tint[j]=value(i,j);
    }
    subject.submit(handles,glGetUniformLocation(handles,"lampData[0]"),packet,true);
    subject.restore();
    float data[8][16]{};
    readLampTarget(fbo,16,8,GL_RED,data);
    for (unsigned i=0;i<8;i++) for (unsigned j=0;j<16;j++)
        require(data[i][j]==value(i,j),"wrong per-cell tint handle");
    std::cout<<"All 128 packed transmission handles recovered\n";
    glDeleteProgram(handles);
    glUseProgram(0);
    glDeleteBuffers(2,vbo);
    glDeleteVertexArrays(1,&vao);
    glDeleteFramebuffers(1,&fbo);
    glDeleteTextures(6,tex);
}
