// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise all combinations of fixed depth, a current pose and coloured
// transmission on one point light. A second light shares its packet.
static void testLampControls(Pass& subject, GLuint program, GLuint output, GLuint texture, int w, int h)
{
    constexpr int side=544, atlas=3*side;
    constexpr unsigned fixed=1, moving=2, colour=4;
    GLuint heap,depth,white,fbo;
    glCreateBuffers(1,&heap);
    glNamedBufferStorage(heap,sizeof(GLuint)*lltint::heapWords,nullptr,GL_DYNAMIC_STORAGE_BIT);
    glClearNamedBufferData(heap,GL_R32UI,GL_RED_INTEGER,GL_UNSIGNED_INT,nullptr);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER,lltint::binding,heap);
    glCreateTextures(GL_TEXTURE_2D,1,&depth);
    glTextureStorage2D(depth,1,GL_DEPTH_COMPONENT32F,atlas,atlas);
    glTextureParameteri(depth,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTextureParameteri(depth,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glCreateFramebuffers(1,&fbo);
    glNamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,depth,0);
    glNamedFramebufferDrawBuffer(fbo,GL_NONE);
    glNamedFramebufferReadBuffer(fbo,GL_NONE);
    require(glCheckNamedFramebufferStatus(fbo,GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"tint producer");
    glCreateTextures(GL_TEXTURE_2D,1,&white);
    glTextureStorage2D(white,1,GL_RGBA32F,1,1);
    const float rgba[]={1,1,1,1};
    glClearTexImage(white,0,GL_RGBA,GL_FLOAT,rgba);
    glBindTextureUnit(0,white);
    std::ifstream input("tintPBRF");
    require(input.good(),"tintPBRF");
    std::string shader="#version 460\n";
    shader.append(std::istreambuf_iterator<char>(input),{});
    const auto writer=Device::link(R"GLSL(#version 460
out vec2 vary_texcoord0;
out vec4 vertex_color;
uniform vec4 factor;
void main()
{
    vec2 p=vec2((gl_VertexID << 1)&2,gl_VertexID&2);
    gl_Position=vec4(2*p-1,0,1);
    vary_texcoord0=p;
    vertex_color=factor;
}
)GLSL",shader.c_str());
    require(writer!=0,"tint writer link");
    glUseProgram(writer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
    lltint::Directory directory;
    std::array<std::array<float,3>,6> expected{};
    for (unsigned face=0;face<6;++face)
    {
        directory.begin(face);
        const float x=float((face%3)*side), y=float((face/3)*side);
        const float tile[]={float(directory.reserve(face)),x,y};
        const float factor[]={.10f+.12f*face,.85f,.25f,.375f};
        directory.flush([&](auto first,auto count,const auto* owners) {
            glNamedBufferSubData(heap,first*sizeof(GLuint),count*sizeof(GLuint),owners);
        });
        glProgramUniform3fv(writer,glGetUniformLocation(writer,"tintFace"),1,tile);
        glProgramUniform4fv(writer,glGetUniformLocation(writer,"factor"),1,factor);
        glViewport(GLint(x),GLint(y),side,side);
        glDrawArrays(GL_TRIANGLES,0,3);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT|GL_BUFFER_UPDATE_BARRIER_BIT);
        directory.publish(face);
        for (int c=0;c<3;++c)
            expected[face][c]=std::round(1023.f*std::exp(-factor[3]*(.35f+2.4f*(1.f-factor[c]))))/1023.f;
    }

    glUseProgram(program);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,output);
    glViewport(0,0,w,h);
    glBindTextureUnit(5,depth);
    const GLint sampler=glGetUniformLocation(program,"proj_shadow_atlas");
    glProgramUniform1i(program,sampler,5);
    const GLint packed=glGetUniformLocation(program,"lampData[0]");
    subject.frame=1;
    auto draw=[&](unsigned face,unsigned flags,bool lamp,bool other) {
        // Poison other pages. Disabling the fixed blocker keeps an empty
        // complete cube, allowing a current pose or sheet in isolation.
        const float dark=.7f, lit=1;
        const int x=(face%3)*side, y=(face/3)*side;
        glClearTexImage(depth,0,GL_DEPTH_COMPONENT,GL_FLOAT,&dark);
        const int stripe=(flags&fixed) ? 250 : 0;
        glClearTexSubImage(depth,0,x+stripe,y,0,side-stripe,side,1,GL_DEPTH_COMPONENT,GL_FLOAT,&lit);
        const float blank[4]{};
        glClearBufferfv(GL_COLOR,0,blank);
        lllamp::Packet packet;
        auto add=[&]() { return packet.append(nullptr,[](auto&){ require(false,"unexpected control split"); }); };
        if (other) configureLamp(add(),1,false,true,false);
        if (lamp)
        {
            auto light=add();
            configureLamp(light,0,false,true,true);
            light.casters.mask=(flags&moving) ? (1u<<face) : 0;
            auto& d=light.data;
            d.shadow=flags ? 1.f : 0.f;
            d.tile[3]=1.f/atlas;
            aimCubeFace(d.matrix,int(face));
            for (unsigned j=0;j<6;++j)
            {
                d.cells[4*j]=float((j%3)*side);
                d.cells[4*j+1]=float((j/3)*side);
                d.tint[j]=(flags&colour) ? float(directory.handle(j)) : 0.f;
            }
        }
        subject.submit(program,packed,packet,true);
        subject.restore();
        std::vector<float> out(4*w*h);
        glGetTextureSubImage(texture,0,0,0,0,w,h,1,GL_RGBA,GL_FLOAT,GLsizei(out.size()*4),out.data());
        require(!glGetError(),"control readback");
        return out;
    };
    const auto other=draw(0,0,false,true);
    float error=0;
    for (unsigned face=0;face<6;++face)
    {
        std::array<std::vector<float>,8> image;
        for (unsigned mode=0;mode<8;++mode)
        {
            image[mode]=draw(face,mode,true,false);
            const auto pair=draw(face,mode,true,true);
            for (size_t j=0;j<pair.size();++j)
            {
                const float v=image[mode][j];
                require(std::isfinite(v) && std::isfinite(pair[j]),"non-finite lamp control");
                error=std::max(error,std::abs(pair[j]-(v+other[j])));
                if ((mode&colour) && j%4!=3)
                    error=std::max(error,std::abs(v-image[mode-colour][j]*expected[face][j%4]));
            }
        }
        float wall=0,pose=0;
        for (size_t j=0;j<other.size();++j)
        {
            const float light=image[0][j];
            if (light<=1e-6f) continue;
            wall=std::max(wall,light-image[fixed][j]);
            pose=std::max(pose,light-image[moving][j]);
            error=std::max(error,std::abs(image[fixed|moving][j]-image[fixed][j]*image[moving][j]/light));
        }
        require(wall>1e-4f && pose>1e-4f,"missing fixed or posed coverage");
    }
    std::cout<<"Point controls 6 faces x 8 modes, single and paired, maximum error "<<error<<"\n";
    require(error<3e-6f,"independent point controls or neighbouring light leakage");
    glProgramUniform1i(program,sampler,2);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER,lltint::binding,0);
    glDeleteBuffers(1,&heap);
    glDeleteProgram(writer);
    glDeleteFramebuffers(1,&fbo);
    glDeleteTextures(1,&depth);
    glDeleteTextures(1,&white);
}
