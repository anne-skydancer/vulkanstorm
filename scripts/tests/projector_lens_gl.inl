// SPDX-License-Identifier: GPL-3.0-or-later
// Included by point_shadow_gl.cpp. Use the actual fixed vertex programs,
// including the two layouts shared with transmission. A fragment marker
// observes coverage before any depth, alpha or transmission operations.
static GLuint fixedLensProgram(const char* path)
{
    std::ifstream input(path);
    require(input.good(),path);
    std::vector<std::string> lines;
    for (std::string line;std::getline(input,line);) lines.push_back(line+"\n");
    require(lllampclip::wrap(lines,false),"fixed clip entry");
    std::string vertex;
    for (auto& s:lines) vertex+=s;
    vertex+=R"(
void passTextureIndex() {}
vec2 texture_transform(vec2 uv,vec4 t[2],mat4 m) { return uv; }
)";
    const char* vs=vertex.c_str();
    const char* fs="#version 460\nlayout(location=0) out uint hit;\nvoid main(){hit=1u;}\n";
    const auto id=glCreateProgram();
    for (GLenum stage:{GL_VERTEX_SHADER,GL_FRAGMENT_SHADER})
    {
        const auto shader=glCreateShader(stage);
        glShaderSource(shader,1,stage==GL_VERTEX_SHADER ? &vs : &fs,nullptr);
        glCompileShader(shader);
        GLint ok=0;
        glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
        if (!ok)
        {
            char log[2048]{};
            glGetShaderInfoLog(shader,sizeof(log),nullptr,log);
            throw std::runtime_error(std::string(path)+" "+log);
        }
        glAttachShader(id,shader);
        glDeleteShader(shader);
    }
    glBindAttribLocation(id,0,"position");
    glLinkProgram(id);
    GLint ok=0;
    glGetProgramiv(id,GL_LINK_STATUS,&ok);
    require(ok,"fixed clip link");
    return id;
}

static void testProjectorLens(Device& g)
{
    // At dist=1 and tangent 3, (2,0,-.8) is on the ray to (5,0,-2)
    // but lies behind the lens. Rotate this fixture through all four sides.
    const std::array<View,4> sides{{
        {{},{0,0,1},{0,1,0},{1,0,0},1.01f,12.f,1,1},
        {{},{0,0,-1},{0,1,0},{-1,0,0},1.01f,12.f,1,1},
        {{},{1,0,0},{0,0,1},{0,1,0},1.01f,12.f,1,1},
        {{},{1,0,0},{0,0,-1},{0,-1,0},1.01f,12.f,1,1}
    }};
    const auto prior=state();
    for (const char* path:{"localSolid.glsl","localMask.glsl","localPBR.glsl","localTree.glsl","moving"})
    {
        const GLuint program=path[0]=='m' ? 0 : fixedLensProgram(path);
        unsigned blocked=0, clear=0;
        for (unsigned i=0;i<4;i++)
        {
            const auto& v=sides[i];
            const auto run=[&](float base,float tip,bool clipped) {
                ScopedState scope;
                Positions points;
                for (auto offset:std::array<std::array<float,2>,3>{{{-.15f,-.08f},{.15f,-.08f},{0,.12f}}})
                {
                    Point p{};
                    for (int j=0;j<2;j++)
                        p[j]=v.front[j]*(2.5f*base+offset[0])+(i<2?v.up:v.right)[j]*offset[1];
                    p[2]=points.size()==2 ? -tip : -base;
                    points.push_back(p);
                }
                g.upload(points,{0,1,2});
                auto view=v;
                if (clipped) view.lens=lllampclip::side(i+1,1.01f);
                constexpr int layer=2; // deliberately independent of the logical side
                if (program)
                {
                    glScissor(0,0,pitch,pitch);
                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,g.faces[layer]);
                    const GLuint zero[4]{};
                    glClearBufferuiv(GL_COLOR,0,zero);
                    glUseProgram(program);
                    glBindVertexArray(g.vao[0]);
                    constexpr float scale=480.f/512.f;
                    const float n=v.nearZ,f=v.farZ;
                    const float matrix[16]={v.right[0],v.up[0],-v.front[0],0,
                                            v.right[1],v.up[1],-v.front[1],0,
                                            v.right[2],v.up[2],-v.front[2],0,0,0,0,1};
                    const float proj[16]={scale,0,0,0,0,scale,0,0,0,0,-(f+n)/(f-n),-1,0,0,-2*f*n/(f-n),0};
                    glProgramUniformMatrix4fv(program,glGetUniformLocation(program,"modelview_matrix"),1,0,matrix);
                    glProgramUniformMatrix4fv(program,glGetUniformLocation(program,"projection_matrix"),1,0,proj);
                    const auto plane=lllampclip::projected(view.lens,scale,scale);
                    glProgramUniform3fv(program,glGetUniformLocation(program,"lampLens"),1,plane.data());
                    if (clipped) glEnable(GL_CLIP_DISTANCE0);
                    glDrawElements(GL_TRIANGLES,3,GL_UNSIGNED_INT,nullptr);
                }
                else
                {
                    const GLsizei count=3;
                    const void* first=nullptr;
                    g.draw(view,layer,{0,0,pitch,pitch},1,&count,&first);
                    require(!glIsEnabled(GL_CLIP_DISTANCE0),"clip leaked into resolve");
                }
                std::vector<GLuint> data(pitch*pitch);
                glGetTextureSubImage(g.output,0,0,0,layer,pitch,pitch,1,GL_RED_INTEGER,GL_UNSIGNED_INT,
                                     GLsizei(data.size()*sizeof(GLuint)),data.data());
                require(!glGetError(),"lens readback");
                return data;
            };
            const auto hits=[](const auto& data) {
                return unsigned(std::count_if(data.begin(),data.end(),[](GLuint x){return x!=0;}));
            };
            const auto behind=hits(run(.8f,.8f,false));
            const auto corrected=hits(run(.8f,.8f,true));
            require(behind>0 && corrected==0,"behind-lens shadow");
            blocked+=behind;
            clear+=corrected;
            const auto legal=run(1.3f,1.3f,false);
            const auto front=run(1.3f,1.3f,true);
            if (!hits(legal) || legal!=front)
            {
                unsigned different=0;
                for (std::size_t n=0; n<legal.size(); ++n) different += legal[n]!=front[n];
                std::cerr << path << " side " << i+1 << ", unclipped " << hits(legal)
                          << ", clipped " << hits(front) << ", changed " << different << std::endl;
                throw std::runtime_error("front caster changed");
            }
            const auto crossing=hits(run(.8f,1.3f,true));
            require(crossing>0 && crossing<hits(run(.8f,1.3f,false)),"crossing triangle");
        }
        if (program) glDeleteProgram(program);
        std::cout << path << " behind lens " << blocked << " -> " << clear
                  << ", four sides, front and crossing passed\n";
    }
    require(prior==state(),"lens state leak");
}
