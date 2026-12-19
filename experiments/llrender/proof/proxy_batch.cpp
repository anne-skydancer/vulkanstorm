// SPDX-License-Identifier: GPL-3.0-or-later
// Independent GL control. Reuse the production pass fixture unchanged.
#define main original_fixture_main
#include "proxy_pass_test.cpp"
#undef main
#include <cstring>
#include <span>

namespace
{
using namespace llproxy;
using Clock=std::chrono::steady_clock;
constexpr int block=6;
using Bounds=std::array<GLint,24>;
struct Lamp { View v[6]{}; U32 mask{}; };
using Lamps=std::span<const Lamp>;

std::vector<Lamp> loadCrowd(Pass& subject,const char* path)
{
    std::ifstream input(path,std::ios::binary);
    auto read=[&](void* data,size_t n) {
        require(bool(input.read(static_cast<char*>(data),n)),"short crowd input");
    };
    auto number=[&](U32 high) {
        U32 value;
        read(&value,4);
        require(value && value<=high,"crowd size");
        return value;
    };
    require(number(60)==60,"incomplete crowd");
    auto& p=subject.model.positions;
    auto& t=subject.model.indices;
    for (U32 j=0;j<60;j++)
    {
        const auto nv=number(100000),nt=number(60000);
        const U32 base=U32(p.size()),start=U32(t.size());
        p.resize(base+nv); t.resize(start+nt*3);
        read(p.data()+base,nv*sizeof(Point));
        read(t.data()+start,nt*3*sizeof(Index));
        for (size_t i=start;i<t.size();i++) { require(t[i]<nv,"index"); t[i]+=base; }
        Range& r=subject.ranges.emplace_back();
        for (int k=0;k<3;k++)
        {
            float lo=p[base][k],hi=lo;
            for (size_t i=base;i<p.size();i++)
            {
                lo=std::min(lo,p[i][k]); hi=std::max(hi,p[i][k]);
            }
            r.center[k]=(lo+hi)*.5f;
            r.extent[k]=(hi-lo)*.5f+.002f;
        }
        r.count=GLsizei(nt*3);
        r.offset=reinterpret_cast<void*>(start*sizeof(Index));
        r.own=j==25;
    }
    subject.gpu.upload(p,t);
    subject.available=true;
    subject.frame=1;
    std::vector<Lamp> lamps(number(256));
    for (auto& lamp:lamps)
    {
        const U32 count=number(6);
        lamp.mask=(1u<<count)-1;
        for (U32 i=0;i<count;i++)
        {
            float f[4][4];
            read(f,sizeof(f));
            View& v=lamp.v[i];
            v.nearZ=f[0][3]; v.farZ=f[3][3];
            v.tanX=v.tanY=512.f/544.f;
            for (int k=0;k<3;k++)
            {
                v.origin[k]=f[0][k]; v.front[k]=f[3][k];
                v.right[k]=f[1][k]; v.up[k]=f[2][k];
            }
        }
    }
    require(input.peek()==EOF,"trailing input");
    return lamps;
}

struct Work
{
    U32 lights{},faces{},own{},misses{};
    U64 submitted{},pixels{};
    bool operator==(const Work&) const=default;
};

struct Capture
{
    Bounds bounds{};
    float farZ{};
    std::vector<U32> pixels;
    bool operator==(const Capture&) const=default;
};

// The publication is consumed before any slot can be reused. Include all
// three extra texels outside the advertised receiver support so this reads
// every single resolved pixel, including zero coverage and guard regions.
Capture inspect(GLuint program)
{
    Capture result;
    glGetUniformfv(program,glGetUniformLocation(program,"proxyFar"),&result.farZ);
    if (!result.farZ) return result;
    GLint active=0,texture=0,sampler=0;
    glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
    glActiveTexture(GL_TEXTURE0+unit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY,&texture);
    glActiveTexture(active);
    glGetIntegeri_v(GL_SAMPLER_BINDING,unit,&sampler);
    require(texture && !sampler,"inactive publication");
    for (int i=0;i<6;++i)
    {
        const auto key="proxyBounds["+std::to_string(i)+"]";
        auto b=result.bounds.data()+i*4;
        glGetUniformiv(program,glGetUniformLocation(program,key.c_str()),b);
        if (!b[2] && !b[3]) continue;
        const int x=std::max(0,b[0]-3),y=std::max(0,b[1]-3);
        const int w=std::min(pitch,b[2]+3)-x,h=std::min(pitch,b[3]+3)-y;
        require(w>0 && h>0 && w<=pitch && h<=pitch,"publication bounds");
        size_t start=result.pixels.size();
        result.pixels.resize(start+w*h);
        glGetTextureSubImage(texture,0,x,y,i,w,h,1,GL_RED_INTEGER,GL_UNSIGNED_INT,w*h*4,
                             result.pixels.data()+start);
    }
    return result;
}

struct Face
{
    int layer;
    Rect rect;
    GLsizei counts[60];
    const void* offsets[60];
    GLsizei n;
};
struct Publication { size_t first,last; Bounds bounds{}; };

// Hold at most six independent outputs, never a previous pose. The depth
// scratch, programs, VAOs and resident geometry are shared by all slots.
struct Queue
{
    Pass& subject;
    Device& g;
    struct Slot { GLuint output{},faces[6]{}; } slots[block];
    GLuint buffer{};
    std::vector<Face> faces;
    std::vector<Publication> jobs;
    std::vector<std::byte> data;
    int stride{};
    explicit Queue(Pass& p):subject(p),g(p.gpu)
    {
        glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT,&stride);
        require(stride>0 && stride<=4096,"UBO alignment");
        stride=(64+stride-1)/stride*stride;
        glCreateBuffers(1,&buffer);
        slots[0].output=g.output;
        std::copy_n(g.faces,6,slots[0].faces);
        for (int j=1;j<block;++j)
        {
            auto& target=slots[j];
            glCreateTextures(GL_TEXTURE_2D_ARRAY,1,&target.output);
            glTextureStorage3D(target.output,1,GL_R32UI,pitch,pitch,6);
            glTextureParameteri(target.output,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glTextureParameteri(target.output,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glTextureParameteri(target.output,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
            glTextureParameteri(target.output,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            glCreateFramebuffers(6,target.faces);
            for (int i=0;i<6;++i)
            {
                glNamedFramebufferTextureLayer(target.faces[i],GL_COLOR_ATTACHMENT0,target.output,0,i);
                require(glCheckNamedFramebufferStatus(target.faces[i],GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,
                        "incomplete output");
            }
        }
    }
    ~Queue()
    {
        glDeleteBuffers(1,&buffer);
        for (int j=1;j<block;++j)
        {
            glDeleteFramebuffers(6,slots[j].faces);
            glDeleteTextures(1,&slots[j].output);
        }
    }
    Work prepare(Lamps lamps)
    {
        Work work;
        jobs.clear();
        // Keep vector capacity, including the record storage, between calls.
        size_t used=0;
        for (const auto& lamp:lamps)
        {
            Publication job{used,used,{}};
            if (subject.available && subject.frame==LLFrameTimer::getFrameCount())
            for (int i=0;i<6;++i)
            {
                if (!(lamp.mask&(1u<<i))) continue;
                const auto& v=lamp.v[i];
                if (!(v.nearZ>0 && v.farZ>v.nearZ && v.tanX>0 && v.tanY>0)) continue;
                if (used==faces.size()) faces.emplace_back();
                Face& face=faces[used];
                face.rect={};
                face.layer=i;
                face.n=0;
                for (const auto& obj:subject.ranges)
                {
                    if (!face.rect.include(obj,v)) continue;
                    face.counts[face.n]=obj.count;
                    face.offsets[face.n++]=obj.offset;
                    work.submitted+=obj.count/3;
                    work.own+=obj.own;
                }
                if (!face.n) continue;
                const auto area=face.rect.padded(6);
                work.pixels+=(area[2]-area[0])*(area[3]-area[1]);
                const auto bounds=face.rect.padded(3);
                std::copy(bounds.begin(),bounds.end(),job.bounds.begin()+4*i);
                constexpr float zoom=float(halfInterior*2)/pitch;
                const float values[4][4]={
                    {v.origin[0],v.origin[1],v.origin[2],v.nearZ},
                    {v.right[0],v.right[1],v.right[2],zoom/v.tanX},
                    {v.up[0],v.up[1],v.up[2],zoom/v.tanY},
                    {v.front[0],v.front[1],v.front[2],v.farZ}
                };
                if (data.size()<(used+1)*stride) data.resize((used+1)*stride);
                std::memcpy(data.data()+used*stride,values,sizeof(values));
                ++used;
            }
            else ++work.misses;
            job.last=used;
            jobs.push_back(job);
            work.lights+=used>job.first;
        }
        work.faces=U32(used);
        return work;
    }
    void render(size_t slot,size_t face)
    {
        const auto& f=faces[face];
        const auto area=f.rect.padded(6);
        glScissor(area[0],area[1],area[2]-area[0],area[3]-area[1]);
        glBindBufferRange(GL_UNIFORM_BUFFER,0,buffer,face*stride,64);
        glEnable(GL_DEPTH_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,g.ms);
        const float one=1.f;
        glClearBufferfv(GL_DEPTH,0,&one);
        glUseProgram(g.caster);
        glBindVertexArray(g.vao[0]);
        glMultiDrawElements(GL_TRIANGLES,f.counts,GL_UNSIGNED_INT,f.offsets,f.n);
        glDisable(GL_DEPTH_TEST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,slots[slot].faces[f.layer]);
        glBindTextureUnit(12,g.depth);
        glUseProgram(g.resolve);
        glBindVertexArray(g.vao[1]);
        glDrawArrays(GL_TRIANGLES,0,3);
    }
    Work submit(GLuint program,Lamps lamps,int width,Clock::time_point& prepared,
                std::vector<Capture>* capture=nullptr)
    {
        if (!width)
        {
            subject.meter={};
            for (const auto& lamp:lamps)
            {
                subject.reset(program);
                subject.publish(program,lamp.v,lamp.mask);
                if (capture) capture->push_back(inspect(program));
            }
            subject.restore();
            const auto& m=subject.meter;
            return {m.lights,m.faces,m.own,m.misses,m.submitted,m.pixels};
        }
        const auto work=prepare(lamps);
        prepared=Clock::now();
        if (work.faces) glNamedBufferData(buffer,work.faces*stride,data.data(),GL_STREAM_DRAW);
        for (size_t first=0;first<lamps.size();first+=width)
        {
            const size_t last=std::min(first+width,lamps.size());
            if (jobs[first].first<jobs[last-1].last)
            {
                ScopedState guard;
                for (size_t j=first;j<last;++j)
                    for (size_t i=jobs[j].first;i<jobs[j].last;++i) render(j-first,i);
            }
            // Resume the original light order with the lighting state active.
            // There are no draws in this dummy consumer. The validation run
            // reads the actual binding and published uniforms per lamp.
            for (size_t j=first;j<last;++j)
            {
                subject.reset(program);
                if (jobs[j].first<jobs[j].last)
                {
                    subject.bind();
                    if (width>1) glBindTextureUnit(unit,slots[j-first].output);
                    glProgramUniform4iv(program,glGetUniformLocation(program,"proxyBounds[0]"),6,jobs[j].bounds.data());
                    glProgramUniform1f(program,glGetUniformLocation(program,"proxyFar"),lamps[j].v[0].farZ);
                }
                if (capture) capture->push_back(inspect(program));
            }
        }
        subject.restore();
        return work;
    }
};

constexpr int widths[]={0,1,block};
struct Verified { Work work; size_t covered,partial; };

Verified verify(GLuint program,Queue& queue,Lamps lamps)
{
    const auto prior=state();
    std::vector<Capture> reference;
    Verified result{};
    for (auto width:widths)
    {
        const U32 poison=0xffffffff;
        for (auto& slot:queue.slots) glClearTexImage(slot.output,0,GL_RED_INTEGER,GL_UNSIGNED_INT,&poison);
        std::vector<Capture> current;
        Clock::time_point prepared;
        const auto work=queue.submit(program,lamps,width,prepared,&current);
        require(state()==prior && current.size()==lamps.size(),"state or publication leak");
        if (width)
        {
            require(work==result.work,"workload changed");
            require(current==reference,"packed depth, votes, region or publication changed");
            continue;
        }
        size_t pixels=0;
        for (const auto& c:current)
        {
            pixels+=c.pixels.size();
            for (auto x:c.pixels)
            {
                const auto votes=((x>>24)&15)+(x>>28);
                require(votes<=8,"incomplete resolve");
                result.covered+=votes>0;
                result.partial+=votes>0 && votes<8;
            }
        }
        require(pixels==work.pixels,"unchecked support");
        result.work=work;
        reference=std::move(current);
    }
    return result;
}

void timed(render::gl46::Context& gl,GLuint program,Queue& queue,Lamps lamps)
{
    const auto v=verify(program,queue,lamps);
    const auto m=v.work;
    require(m.own && m.lights && !m.misses && v.partial,"empty workload");
    std::cout<<"work "<<lamps.size()<<' '<<m.lights<<' '<<m.faces<<' '<<m.own<<' '<<m.submitted<<' '
             <<m.pixels<<' '<<v.covered<<' '<<v.partial<<' '<<queue.stride<<'\n';
    constexpr int runs=48, warm=6;
    constexpr int order[6][3]={{0,1,2},{1,2,0},{2,0,1},{2,1,0},{0,2,1},{1,0,2}};
    GLuint query[6];
    gl.GenQueries(6,query);
    struct Record { double prepare,submit,total,gpu; };
    Record stats[runs][3]{};
    for (int i=-warm;i<runs;++i)
    {
        const auto& row=order[(i+warm)%6];
        for (auto test:row)
        {
            gl.QueryCounter(query[2*test],GL_TIMESTAMP);
            const auto start=Clock::now();
            auto split=start;
            const auto meter=queue.submit(program,lamps,widths[test],split);
            const auto end=Clock::now();
            gl.QueryCounter(query[2*test+1],GL_TIMESTAMP);
            require(meter==m,"timed work changed");
            if (i>=0)
            {
                auto ns=[](Clock::duration d){return std::chrono::duration<double,std::nano>(d).count();};
                stats[i][test]={ns(split-start),ns(end-split),ns(end-start),0};
            }
        }
        // Keep one paired triplet in flight. Any wait is outside all three
        // samples and each variant occupies each queue position equally.
        for (auto test:row)
        {
            GLuint64 a,b;
            gl.GetQueryObjectui64v(query[2*test],GL_QUERY_RESULT,&a);
            gl.GetQueryObjectui64v(query[2*test+1],GL_QUERY_RESULT,&b);
            require(b>a,"invalid query");
            if (i>=0) stats[i][test].gpu=double(b-a);
        }
    }
    gl.DeleteQueries(6,query);
    for (auto& triplet:stats)
    {
        std::cout<<"ns";
        for (auto& r:triplet) std::cout<<' '<<r.prepare<<' '<<r.submit<<' '<<r.total<<' '<<r.gpu;
        std::cout<<'\n';
    }
}
}

int main(int argc,char** argv)
try
{
    require(argc==2,"input file");
    render::gl46::Context gl;
#define LOAD(name,type) name=reinterpret_cast<type>(wglGetProcAddress(#name)); require(name!=nullptr,#name);
    ENTRY_POINTS(LOAD)
#undef LOAD
    std::cout<<"renderer "<<glGetString(GL_RENDERER)<<"\nversion "<<glGetString(GL_VERSION)<<'\n';
    Pass subject;
    require(subject.startup(),"proxy startup");
    const auto room=loadCrowd(subject,argv[1]);
    const GLuint program=llcomposite::Device::link(source::screen,
        "#version 460\nuniform ivec4 proxyBounds[6]; uniform float proxyFar;\n"
        "layout(location=0) out vec4 testColour;\n"
        "void main(){testColour=vec4(proxyBounds[int(gl_FragCoord.x)%6])*proxyFar;}\n");
    require(program!=0,"consumer");
    glUseProgram(program);
    {
        Queue queue(subject);
        require(room.size()==46,"changed lamp census");
        // Repeat empty and stale publications within and across batches.
        std::vector<Lamp> edge(room.begin(),room.begin()+10);
        edge[2].mask=edge[6].mask=edge[9].mask=0;
        require(verify(program,queue,edge).work.lights==7,"missing blank controls");
        subject.frame=0;
        require(verify(program,queue,edge).work.misses==edge.size(),"stale pose admitted");
        subject.frame=1;
        timed(gl,program,queue,Lamps(room).first(8));
        timed(gl,program,queue,room);
        // Stress only. Translate a duplicate lamp set relative to this same
        // crowd, keeping original face bases and near/far ranges.
        auto high=room;
        for (auto light:room)
        {
            for (auto& v:light.v)
            {
                v.origin[0]+=.17f;
                v.origin[1]-=.09f;
                v.origin[2]+=.11f;
            }
            high.push_back(light);
        }
        timed(gl,program,queue,high);
        adversarial(subject.gpu);
        require(verify(program,queue,edge).work.lights==7,"state poison changed coverage");
    }
    glUseProgram(0);
    glDeleteProgram(program);
    subject.release();
    require(!glGetError() && !gl.errors,"GL diagnostics");
    std::cout<<"PASS 4.6 proxy batch\n";
    return 0;
}
catch (const std::exception& e)
{
    std::cerr<<e.what()<<"\n";
    return 1;
}
