// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include "alpha_indirect.h"
#include "../core/alpha_owned.h"
#include <cstring>
#include <unordered_map>

namespace render::gl46
{
// One primary allocation per stream. VAOs bind the current live source.
class OwnedAlpha final
{
    using Id=alpha_owned::Id;
    using Word=alpha_owned::Word;
    using Mesh=alpha_owned::Mesh;
    using Palette=alpha_owned::Palette;
    using Command=alpha_owned::Command;
    static constexpr Id slotBytes=2u<<20;
    static constexpr Id slots=3;
    struct Layout
    {
        GLuint vao{}, vertices{}, indices{};
        Id revision{};
        std::array<alpha_owned::Attribute,14> fields{};
    };
    struct Use { Id revision{}, serial{}; };
    struct Pose { Word first,count; };
    Device& device;
    Api& gl;
    std::unordered_map<Id,Layout> layouts;
    std::unordered_map<GLuint,Use> uses;
    std::unordered_map<Id,Id> publications;
    Id display{}, fence[slots]{};
    GLuint poses{};
    float* mapped{};
    Word slot{};
    bool writable{};
    std::vector<float> packed;
    std::unordered_map<const void*,Pose> poseKeys;

    void clear(Layout& v) noexcept
    {
        if (!v.revision) return;
        gl.VertexArrayVertexBuffers(v.vao,0,GLsizei(v.fields.size()),nullptr,nullptr,nullptr);
        gl.VertexArrayElementBuffer(v.vao,0);
        v.vertices=v.indices=0;
        v.revision=0;
        ++stats.clears;
    }

    GLuint array(const Mesh& mesh)
    {
        using Format=alpha_owned::Format;
        const Id key=(mesh.token ? (Id(mesh.vertices)<<32) : 0) | mesh.mask;
        auto& v=layouts[key];
        GLuint buffers[14]{};
        GLintptr offsets[14]{};
        GLsizei strides[14]{};
        const bool same=mesh.token ? v.revision!=0 : v.revision==mesh.revision;
        if (same && (v.vertices!=mesh.vertices || v.indices!=mesh.indices)) return 0;
        for (GLuint i=0;i<mesh.attributes.size();++i)
        {
            const auto& a=mesh.attributes[i];
            const auto& old=v.fields[i];
            if (v.vao && old.format!=a.format) return 0;
            if (a.format==Format::unused) continue;
            if (same && (a.offset!=old.offset || a.stride!=old.stride)) return 0;
            if (!a.stride || a.offset>=(mesh.token ? mesh.pageBytes : mesh.vertexBytes) || a.stride>2048) return 0;
            buffers[i]=mesh.vertices;
            offsets[i]=a.offset;
            strides[i]=GLsizei(a.stride);
        }
        if (same) { ++stats.hits; return v.vao; }
        if (!v.vao)
        {
            gl.CreateVertexArrays(1,&v.vao);
            for (GLuint i=0;i<mesh.attributes.size();++i)
            {
                const auto f=mesh.attributes[i].format;
                if (f==Format::unused) continue;
                gl.VertexArrayAttribBinding(v.vao,i,i);
                gl.EnableVertexArrayAttrib(v.vao,i);
                switch (f)
                {
                case Format::index: gl.VertexArrayAttribIFormat(v.vao,i,1,GL_UNSIGNED_INT,0); break;
                case Format::joints: gl.VertexArrayAttribIFormat(v.vao,i,4,GL_UNSIGNED_SHORT,0); break;
                case Format::color: gl.VertexArrayAttribFormat(v.vao,i,4,GL_UNSIGNED_BYTE,GL_TRUE,0); break;
                default: gl.VertexArrayAttribFormat(v.vao,i,GLint(f),GL_FLOAT,GL_FALSE,0); break;
                }
            }
            try { Device::check("alpha vertex array"); }
            catch (...)
            {
                if (v.vao) gl.DeleteVertexArrays(1,&v.vao);
                v={};
                throw;
            }
            ++stats.arrays;
        }
        gl.VertexArrayVertexBuffers(v.vao,0,GLsizei(mesh.attributes.size()),buffers,offsets,strides);
        gl.VertexArrayElementBuffer(v.vao,mesh.indices);
        v.fields=mesh.attributes;
        v.revision=mesh.revision;
        v.vertices=mesh.vertices;
        v.indices=mesh.indices;
        ++stats.binds;
        return v.vao;
    }
public:
    struct Stats
    {
        Id supplied{}, bytes{}, failed{}, binds{}, hits{}, arrays{}, clears{}, released{}, stale{};
        Id issued{}, declined{}, checks{}, mismatches{}, immutable{};
        Id uploads{}, reused{}, paletteBytes{}, busy{}, full{};
        Id arenaDraws{}, relocated{}, grouped{}, merged{}, groups{}, cross{}, directGroups{};
    } stats;

    void forget(Id token) noexcept { publications.erase(token); }

    void dropPage(Word name) noexcept
    {
        for (auto it=layouts.begin();it!=layouts.end();)
        {
            if ((it->first>>32)!=name) { ++it; continue; }
            if (it->second.vao) gl.DeleteVertexArrays(1,&it->second.vao);
            it=layouts.erase(it);
        }
    }

    // Storage belongs to the pool after transfer. Only the pool counts
    // these bytes and only the pool can return a name for reuse.
    Word allocate(Word bytes) noexcept
    {
        if (!poses || !bytes) return 0;
        GLuint name{};
        try
        {
            device.owner();
            gl.CreateBuffers(1,&name);
            gl.NamedBufferStorage(name,bytes,nullptr,GL_DYNAMIC_STORAGE_BIT);
            Device::check("mesh supply");
            ++stats.supplied;
            stats.bytes+=bytes;
            return name;
        }
        catch (...)
        {
            if (name) gl.DeleteBuffers(1,&name);
            ++stats.failed;
            return 0;
        }
    }

    // Drop VAO references before the publisher can recycle the name.
    Id detach(Word name)
    {
        const auto it=uses.find(name);
        if (it==uses.end()) return 0;
        device.owner();
        for (auto& pair:layouts)
            if (pair.second.vertices==name || pair.second.indices==name) clear(pair.second);
        const auto serial=it->second.serial;
        uses.erase(it);
        ++stats.released;
        return serial;
    }

    explicit OwnedAlpha(Device& d)
        :device(d),gl(d.gl)
    {
        device.owner();
        const auto flags=GL_MAP_PERSISTENT_BIT|GL_MAP_COHERENT_BIT|GL_MAP_WRITE_BIT;
        device.admit(slots*slotBytes);
        gl.CreateBuffers(1,&poses);
        gl.NamedBufferStorage(poses,slots*slotBytes,nullptr,flags);
        mapped=static_cast<float*>(gl.MapNamedBufferRange(poses,0,slots*slotBytes,flags));
        if (!mapped)
        {
            gl.DeleteBuffers(1,&poses);
            throw std::runtime_error("M5 palette ring mapping");
        }
        device.account(slots*slotBytes);
    }
    OwnedAlpha(const OwnedAlpha&)=delete;
    OwnedAlpha& operator=(const OwnedAlpha&)=delete;

    void begin(Id id)
    {
        device.owner();
        if (!poses || !id || id<=display) throw std::logic_error("alpha display order");
        display=id;
        for (auto& pair:layouts) if (!(pair.first>>32)) clear(pair.second);
        packed.clear();
        poseKeys.clear();
        slot=Word(id%slots);
        writable=fence[slot]<=device.timeline.completed();
    }

    // One coherent slice per display. Equal pointers alone cannot prove
    // equal poses. Compare packed bytes and append on a same-frame change.
    Palette palette(Id id,const void* identity,const float* data,Word joints)
    {
        device.owner();
        if (!poses || !display || display!=id || !identity || !data || !joints) return {};
        if (!writable) { ++stats.busy; return {}; }
        const Id size=Id(joints)*12, bytes=size*sizeof(float);
        const Word base=Word(slot*slotBytes/16);
        auto& row=poseKeys[identity];
        if (row.count==size && !std::memcmp(data,packed.data()+row.first,bytes))
        {
            ++stats.reused;
            return {poses,base+row.first/4,joints,id};
        }
        if (size>slotBytes/sizeof(float)-packed.size()) { ++stats.full; return {}; }
        const Word first=Word(packed.size());
        packed.insert(packed.end(),data,data+size);
        std::memcpy(mapped+base*4+first,packed.data()+first,bytes);
        row={first,Word(size)};
        fence[slot]=device.timeline.next();
        ++stats.uploads;
        stats.paletteBytes+=bytes;
        return {poses,base+first/4,joints,id};
    }

    bool submit(Id id,const Mesh& mesh,const Command& command,bool sample,
                AlphaIndirect* ring=nullptr,const alpha_owned::Draw* run=nullptr,Word count=1,
                GLuint* issuedArray=nullptr)
    {
        device.owner();
        if (!poses || !display || id!=display || !mesh.valid(command) || !count || count>64 ||
            (count>1 && (!mesh.token || !ring || !run))) return false;
        // The GL command stream orders later writes to a published name.
        // Never accept a stale descriptor after a newer publication.
        AlphaIndirect::Entry entries[64];
        bool cross=false;
        if (mesh.token)
        {
            for (Word i=0;i<count;++i)
            {
                const auto& m=i ? run[i].mesh : mesh;
                const auto& c=i ? run[i].command : command;
                if (!m.token || !m.valid(c) || m.vertices!=mesh.vertices || m.indices!=mesh.indices ||
                    c.indexBytes!=command.indexBytes || m.mask!=mesh.mask ||
                    m.restoreArray!=mesh.restoreArray || m.pageBytes!=mesh.pageBytes ||
                    m.pageIndexBytes!=mesh.pageIndexBytes) return false;
                auto& latest=publications[m.token];
                if (latest>m.revision) { ++stats.stale; ++stats.declined; return false; }
                latest=m.revision;
                entries[i]={c.count,1,c.firstIndex+m.indexOffset/c.indexBytes,std::int32_t(m.baseVertex),i};
                cross|=mesh.token!=m.token;
                sample|=i && run[i].sample;
            }
        }
        else
        {
            auto& vertex=uses[mesh.vertices];
            auto& index=uses[mesh.indices];
            if (vertex.revision>mesh.revision || index.revision>mesh.revision)
            {
                ++stats.stale;
                ++stats.declined;
                return false;
            }
            vertex=index=Use{mesh.revision,device.timeline.next()};
        }
        const auto vao=array(mesh);
        if (!vao) { ++stats.declined; return false; }
        if (sample)
        {
            GLint previous{};
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&previous);
            if (GLuint(previous)!=mesh.restoreArray) { ++stats.mismatches; return false; }
        }
        gl.BindVertexArray(vao);
        if (sample)
        {
            GLint v{},e{},a{},vi{},ei{};
            gl.GetIntegeri_v(GL_VERTEX_BINDING_BUFFER,0,&v);
            glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING,&e);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&a);
            gl.GetNamedBufferParameteriv(mesh.vertices,GL_BUFFER_IMMUTABLE_STORAGE,&vi);
            gl.GetNamedBufferParameteriv(mesh.indices,GL_BUFFER_IMMUTABLE_STORAGE,&ei);
            ++stats.checks;
            stats.immutable+=vi && ei;
            if (GLuint(v)!=mesh.vertices || GLuint(e)!=mesh.indices || GLuint(a)!=vao || vao==mesh.restoreArray)
            {
                ++stats.mismatches;
                gl.BindVertexArray(mesh.restoreArray);
                return false;
            }
        }
        bool sent=true;
        if (!mesh.token) sent=device.submitAlpha(command);
        else
        {
            if (count>1 && ring->draw(entries,count,command.indexBytes))
            {
                ++stats.groups;
                stats.cross+=cross;
                stats.grouped+=count;
                stats.merged+=count-1;
            }
            else
            {
                stats.directGroups+=count>1;
                for (Word i=0;i<count;++i)
                {
                    const auto& e=entries[i];
                    gl.DrawElementsBaseVertex(GL_TRIANGLES,GLsizei(e.count),
                        command.indexBytes==2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT,
                        reinterpret_cast<const void*>(std::uintptr_t(e.firstIndex)*command.indexBytes),e.baseVertex);
                }
            }
            stats.arenaDraws+=count;
            // Count layout reuse per logical draw, including all subsequent
            // commands using the same VAO within this run.
            stats.hits+=count-1;
            // Same skin and avatar were checked before the run. The first
            // item called palette(), all later items borrow the same range.
            for (Word i=1;i<count;++i) stats.reused+=run[i].storagePalette;
            for (Word i=0;i<count;++i) stats.relocated+=entries[i].baseVertex!=0 ||
                entries[i].firstIndex!=(i ? run[i].command : command).firstIndex;
        }
        gl.BindVertexArray(mesh.restoreArray);
        if (sent && issuedArray) *issuedArray=vao;
        if (sent) stats.issued+=count;
        return sent;
    }

    // Called after the display's last receipt has completed and before
    // closing its device. Do not query or delete names after context loss.
    void close()
    {
        device.owner();
        if (!poses) return;
        for (const auto& pair:uses)
            if (pair.second.serial>device.timeline.completed())
                throw std::logic_error("mesh storage still active");
        if (*std::max_element(std::begin(fence),std::end(fence))>device.timeline.completed())
            throw std::logic_error("alpha storage still active");
        display=0;
        for (auto& pair:layouts) if (pair.second.vao) gl.DeleteVertexArrays(1,&pair.second.vao);
        layouts.clear();
        uses.clear();
        publications.clear();
        gl.UnmapNamedBuffer(poses);
        gl.DeleteBuffers(1,&poses);
        poses=0;
        mapped=nullptr;
        device.stats.committed-=slots*slotBytes;
    }
};
}
