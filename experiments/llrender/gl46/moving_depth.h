// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "context_win32.h"
#include "../core/world_proxy.h"
#include "../proof/generated/proxy_caster.inl"
#include <cstring>

// Native offscreen adapter for the reduced, already posed stream. One
// scratch multisample layer serves all lamps. The caller owns slot lifetime
// and must submit every reader before drawing into the same slot again.
// No GL state is saved or restored. The next pass establishes its own state.
namespace render::gl46
{
class MovingDepth final
{
public:
    using Rows=std::array<std::array<float,4>,4>;
    static constexpr unsigned pitch=544, interior=512, samples=8;
    static_assert(sizeof(Rows)==64 && sizeof(scene::Vec3)==12);

    // From front to back: -Z, +X, -X, +Y, -Y, +Z in light space.
    // The projected aperture of the interior spans [-1,1]. Padding
    // provides the four-read cubic receiver with its complete support.
    static Rows rows(const light_work::Fixed& light,unsigned face)
    {
        const auto& p=light.projection;
        scene::require(face<6);
        constexpr int axes[6][3]={{1,2,3},{-3,2,1},{3,2,-1},{1,-3,2},{1,3,-2},{-1,2,-3}};
        const auto axis=[&](int i,float w) {
            const auto& v=std::abs(i)==1?p.right:std::abs(i)==2?p.up:p.forward;
            const float s=i<0?-1.f:1.f;
            return std::array<float,4>{s*float(v[0]),s*float(v[1]),s*float(v[2]),w};
        };
        const bool narrow=light.demand.faces==1;
        constexpr double zoom=double(interior)/pitch;
        const Rows result={{
            {float(p.apex[0]),float(p.apex[1]),float(p.apex[2]),float(p.nearDepth)},
            axis(axes[face][0],float(zoom/(narrow?p.tanX:1.))),
            axis(axes[face][1],float(zoom/(narrow?p.tanY:1.))),
            axis(axes[face][2],float(p.farDepth))
        }};
        for (const auto& v:result) scene::check(v);
        scene::require(result[0][3]>0 && result[3][3]>result[0][3] && result[1][3]>0 && result[2][3]>0);
        return result;
    }

private:
    struct Slot
    {
        GLuint image{},face[6]{};
        lamps::Mask clean=0;
    };
    struct List
    {
        std::vector<GLsizei> counts;
        std::vector<const void*> starts;
    };
    Context& gl;
    std::vector<Slot> outputs;
    const bool layered;
    std::array<List,6> lists;
    GLuint ms{},scratch{},cast{},resolve{},vao[2]{},buffers[3]{};
    std::size_t stride{};
    std::vector<std::byte> settings;
    std::weak_ptr<const world::Publication> source;
    lamps::Id pose{};
    Handle vertices{},indices{};
    unsigned indexCount{};

    // Context-local dispatch for the operations beyond the base Api.
    PFNGLTEXTURESTORAGE3DMULTISAMPLEPROC storage{};
    PFNGLNAMEDBUFFERDATAPROC data{};
    PFNGLCLEARNAMEDFRAMEBUFFERUIVPROC clear{};
    PFNGLMULTIDRAWELEMENTSPROC multi{};

    template<typename T>
    static T lookup(const char* key)
    {
        auto p=wglGetProcAddress(key);
        const auto v=reinterpret_cast<std::intptr_t>(p);
        if (v>=-1 && v<=3) throw std::runtime_error(key);
        return reinterpret_cast<T>(p);
    }
    void owner() const
    {
        if (!gl.current()) throw std::logic_error("moving depth owner");
    }
    void checkFbo(GLuint fbo) const
    {
        if (gl.CheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("moving depth framebuffer");
    }
    static void check()
    {
        if (glGetError()!=GL_NO_ERROR) throw std::runtime_error("moving depth GL error");
    }
    GLuint link(const char* vertex,const char* fragment)
    {
        const GLuint program=gl.CreateProgram();
        const auto attach=[&](GLenum type,const char* text) {
            const auto shader=gl.CreateShader(type);
            if (!shader) throw std::runtime_error("moving shader allocation");
            gl.ShaderSource(shader,1,&text,nullptr);
            gl.CompileShader(shader);
            GLint compiled{};
            gl.GetShaderiv(shader,GL_COMPILE_STATUS,&compiled);
            char log[4096]{};
            if (compiled) gl.AttachShader(program,shader);
            else gl.GetShaderInfoLog(shader,sizeof(log),nullptr,log);
            gl.DeleteShader(shader);
            if (!compiled) throw std::runtime_error(log);
        };
        try
        {
            attach(GL_VERTEX_SHADER,vertex);
            attach(GL_FRAGMENT_SHADER,fragment);
            gl.LinkProgram(program);
            GLint linked{};
            gl.GetProgramiv(program,GL_LINK_STATUS,&linked);
            if (!linked)
            {
                char log[4096]{};
                gl.GetProgramInfoLog(program,sizeof(log),nullptr,log);
                throw std::runtime_error(log);
            }
            return program;
        }
        catch (...) { gl.DeleteProgram(program); throw; }
    }
    void release() noexcept
    {
        for (auto& s:outputs)
        {
            gl.DeleteFramebuffers(6,s.face);
            glDeleteTextures(1,&s.image);
        }
        gl.DeleteFramebuffers(1,&ms);
        glDeleteTextures(1,&scratch);
        gl.DeleteVertexArrays(2,vao);
        gl.DeleteBuffers(3,buffers);
        if (cast) gl.DeleteProgram(cast);
        if (resolve) gl.DeleteProgram(resolve);
    }
    void baseline()
    {
        gl.ClipControl(GL_LOWER_LEFT,GL_NEGATIVE_ONE_TO_ONE);
        glViewport(0,0,pitch,pitch);
        glDepthRange(0.,1.);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
        glEnable(GL_MULTISAMPLE);
        for (GLenum key:{GL_SCISSOR_TEST,GL_CULL_FACE,GL_DITHER,GL_STENCIL_TEST,GL_BLEND,
                         GL_POLYGON_OFFSET_FILL,GL_RASTERIZER_DISCARD,GL_SAMPLE_MASK,GL_SAMPLE_SHADING,
                         GL_SAMPLE_COVERAGE,GL_SAMPLE_ALPHA_TO_COVERAGE,GL_SAMPLE_ALPHA_TO_ONE,
                         GL_PRIMITIVE_RESTART,GL_PRIMITIVE_RESTART_FIXED_INDEX,GL_DEPTH_CLAMP,
                         GL_COLOR_LOGIC_OP,GL_FRAMEBUFFER_SRGB})
            glDisable(key);
        gl.BindSampler(12,0);
    }
public:
    explicit MovingDepth(Context& context,unsigned slots,bool bank=false)
        :gl(context),outputs(slots),layered(bank)
    {
        owner();
        scene::require(slots>0);
        storage=lookup<decltype(storage)>("glTextureStorage3DMultisample");
        clear=lookup<decltype(clear)>("glClearNamedFramebufferuiv");
        data=lookup<decltype(data)>("glNamedBufferData");
        multi=lookup<decltype(multi)>("glMultiDrawElements");
        GLint n{},alignment{};
        glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT,&alignment);
        gl.GetInternalformativ(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,GL_DEPTH_COMPONENT32F,GL_NUM_SAMPLE_COUNTS,1,&n);
        if (alignment<=0 || n<=0) throw std::runtime_error("moving depth limits");
        std::vector<GLint> modes(n);
        gl.GetInternalformativ(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,GL_DEPTH_COMPONENT32F,GL_SAMPLES,n,modes.data());
        if (std::ranges::find(modes,GLint(samples))==modes.end())
            throw std::runtime_error("moving depth requires eight hardware samples");
        stride=(sizeof(Rows)+alignment-1)/alignment*alignment;
        settings.resize(stride*6);
        try
        {
            cast=link(llproxy::source::cast,llproxy::source::depth);
            resolve=link(llproxy::source::screen,llproxy::source::resolve);
            gl.CreateBuffers(3,buffers);
            gl.CreateVertexArrays(2,vao);
            gl.VertexArrayVertexBuffer(vao[0],0,buffers[0],0,sizeof(scene::Vec3));
            gl.VertexArrayElementBuffer(vao[0],buffers[1]);
            gl.EnableVertexArrayAttrib(vao[0],0);
            gl.VertexArrayAttribFormat(vao[0],0,3,GL_FLOAT,GL_FALSE,0);
            gl.VertexArrayAttribBinding(vao[0],0,0);

            gl.CreateTextures(GL_TEXTURE_2D_MULTISAMPLE_ARRAY,1,&scratch);
            storage(scratch,samples,GL_DEPTH_COMPONENT32F,pitch,pitch,1,GL_TRUE);
            gl.CreateFramebuffers(1,&ms);
            gl.NamedFramebufferTextureLayer(ms,GL_DEPTH_ATTACHMENT,scratch,0,0);
            gl.NamedFramebufferDrawBuffer(ms,GL_NONE);
            gl.NamedFramebufferReadBuffer(ms,GL_NONE);
            checkFbo(ms);
            for (unsigned index=0;index<slots;++index)
            {
                auto& s=outputs[index];
                if (!layered || !index)
                {
                    gl.CreateTextures(GL_TEXTURE_2D_ARRAY,1,&s.image);
                    gl.TextureStorage3D(s.image,1,GL_R32UI,pitch,pitch,layered?GLsizei(slots*6):6);
                    for (GLenum k:{GL_TEXTURE_MIN_FILTER,GL_TEXTURE_MAG_FILTER})
                        gl.TextureParameteri(s.image,k,GL_NEAREST);
                    for (GLenum k:{GL_TEXTURE_WRAP_S,GL_TEXTURE_WRAP_T})
                        gl.TextureParameteri(s.image,k,GL_CLAMP_TO_EDGE);
                }
                gl.CreateFramebuffers(6,s.face);
                for (GLint j=0;j<6;++j)
                {
                    const auto image=layered?outputs[0].image:s.image;
                    gl.NamedFramebufferTextureLayer(s.face[j],GL_COLOR_ATTACHMENT0,image,0,
                                                   (layered?GLint(index)*6:0)+j);
                    checkFbo(s.face[j]);
                }
            }
            check();
        }
        catch (...) { release(); throw; }
    }
    MovingDepth(const MovingDepth&)=delete;
    MovingDepth& operator=(const MovingDepth&)=delete;
    ~MovingDepth()
    {
        if (!gl.current()) std::terminate();
        release();
    }

    GLuint texture(unsigned slot) const
    {
        owner();
        scene::require(!layered || slot==0);
        return outputs.at(slot).image;
    }
    // A world without reduced casters still needs a defined moving term
    // when it follows a display that filled this slot.
    void empty(unsigned slot,lamps::Mask faces)
    {
        owner();
        auto& dst=outputs.at(slot);
        const GLuint value[4]{};
        glDisable(GL_SCISSOR_TEST);
        glColorMask(1,1,1,1);
        for (unsigned j=0;j<6;++j) if ((faces&~dst.clean)&(1u<<j))
            clear(dst.face[j],GL_COLOR,0,value);
        dst.clean|=faces;
    }
    void upload(const world::ProxyBuffer& b,std::span<const scene::Vec3> pts,std::span<const unsigned> ix)
    {
        owner();
        scene::require(b.source && b.pose && b.indexCount==ix.size() &&
                       b.vertices.epoch==b.source->use.epoch && b.indices.epoch==b.source->use.epoch &&
                       b.vertices.id && b.indices.id && b.vertices!=b.indices);
        for (const auto& p:pts) scene::check(p);
        for (auto i:ix) scene::require(i<pts.size());
        source.reset();
        if (!ix.empty())
        {
            data(buffers[0],GLsizeiptr(pts.size_bytes()),pts.data(),GL_STREAM_DRAW);
            data(buffers[1],GLsizeiptr(ix.size_bytes()),ix.data(),GL_STREAM_DRAW);
            check();
        }
        source=b.source;
        pose=b.pose;
        vertices=b.vertices;
        indices=b.indices;
        indexCount=b.indexCount;
    }

    // The packet route shares the ring offsets of the fixed pass. Own
    // raster state once until every job in this batch has been consumed.
    void beginBatch()
    {
        owner();
        scene::require(layered);
        baseline();
        gl.BindTextureUnit(12,scratch);
    }

    // Ordinary moving geometry remains a separate pass. The validated
    // compileMoving result alone selects the reduced part ranges here.
    void draw(unsigned slot,const light_work::Fixed& light,const world::MovingJob& job,
              const world::ProxyBuffer& b,GLuint ring=0,std::span<const std::size_t> offsets={})
    {
        owner();
        auto& dst=outputs.at(slot);
        scene::require((!ring || (layered && offsets.size()==6)) && b.source && b.source==source.lock() &&
                       b.pose==pose && b.vertices==vertices &&
                       b.indices==indices && b.indexCount==indexCount);
        for (auto& list:lists)
        {
            list.counts.clear();
            list.starts.clear();
        }
        for (const auto& part:job.proxies)
        {
            scene::require(part.part<b.parts.size() && part.faces && !(part.faces&~light.demand.moving));
            const auto& r=b.parts[part.part].range;
            scene::require(r.count && r.count<=INT32_MAX && r.count%3==0 &&
                           std::uint64_t(r.first)+r.count<=indexCount);
            for (auto bits=part.faces;bits;bits&=bits-1)
            {
                auto& list=lists.at(std::countr_zero(bits));
                list.counts.push_back(GLsizei(r.count));
                list.starts.push_back(reinterpret_cast<const void*>(std::uintptr_t(r.first)*sizeof(unsigned)));
            }
        }
        if (!ring) baseline();
        if (!ring && !job.proxies.empty())
        {
            for (unsigned j=0;j<6;++j) if (!lists[j].counts.empty())
            {
                const Rows r=rows(light,j);
                std::memcpy(settings.data()+stride*j,&r,sizeof(r));
            }
            data(buffers[2],GLsizeiptr(settings.size()),settings.data(),GL_STREAM_DRAW);
            gl.BindTextureUnit(12,scratch);
        }
        for (unsigned j=0;j<6;++j)
        {
            if (layered && !(light.demand.faces&(1u<<j))) continue;
            const auto& list=lists[j];
            if (list.counts.empty())
            {
                if (layered && (dst.clean&(1u<<j))) continue;
                const GLuint empty[4]{};
                clear(dst.face[j],GL_COLOR,0,empty);
                dst.clean|=1u<<j;
                continue;
            }
            dst.clean&=~(1u<<j);
            gl.BindBufferRange(GL_UNIFORM_BUFFER,0,ring?ring:buffers[2],
                               GLintptr(ring?offsets[j]:stride*j),sizeof(Rows));
            glEnable(GL_DEPTH_TEST);
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,ms);
            constexpr GLfloat one=1.f;
            gl.ClearNamedFramebufferfv(ms,GL_DEPTH,0,&one);
            gl.UseProgram(cast);
            gl.BindVertexArray(vao[0]);
            multi(GL_TRIANGLES,list.counts.data(),GL_UNSIGNED_INT,list.starts.data(),GLsizei(list.counts.size()));
            glDisable(GL_DEPTH_TEST);
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,dst.face[j]);
            gl.UseProgram(resolve);
            gl.BindVertexArray(vao[1]);
            glDrawArrays(GL_TRIANGLES,0,3);
        }
        if (!ring)
        {
            gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
            gl.BindVertexArray(0);
            gl.UseProgram(0);
            check();
        }
    }
};
}
