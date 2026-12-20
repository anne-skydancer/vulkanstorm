// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include "../core/alpha_owned.h"
#include <cstring>
#include <list>

namespace render::gl46
{
// One immutable storage allocation per published mesh, with the original
// planar vertex layout followed by the aligned element stream. No CPU mirror
// or source lifetime is needed after the ordered GL copies.
class OwnedAlpha final
{
    using Id=alpha_owned::Id;
    using Word=alpha_owned::Word;
    using Mesh=alpha_owned::Mesh;
    using Palette=alpha_owned::Palette;
    using Command=alpha_owned::Command;
    static constexpr Id slotBytes=2u<<20;
    static constexpr Id slots=3;
    struct Layout { Word mask; GLuint vao; };
    struct Block
    {
        Id key,bytes,last,display;
        GLuint buffer;
        std::vector<Layout> layouts;
    };
    struct Pose { Word first,count; };
    Device& device;
    Api& gl;
    const Id capacity;
    std::list<Block> recent;
    std::unordered_map<Id,std::list<Block>::iterator> blocks;
    Id display{}, used{}, fence[slots]{};
    GLuint poses{};
    float* mapped{};
    Word slot{};
    bool writable{};
    std::vector<float> packed;
    std::unordered_map<const void*,Pose> poseKeys;

    bool evict(bool pressure)
    {
        if (recent.empty()) return false;
        auto& b=recent.front();
        if (b.last>device.timeline.completed() || b.display==display ||
            (!pressure && display-b.display<120)) return false;
        for (auto v:b.layouts) gl.DeleteVertexArrays(1,&v.vao);
        gl.DeleteBuffers(1,&b.buffer);
        used-=b.bytes;
        device.stats.committed-=b.bytes;
        blocks.erase(b.key);
        recent.pop_front();
        ++stats.evictions;
        return true;
    }

    Block* resident(const Mesh& mesh)
    {
        auto found=blocks.find(mesh.revision);
        if (found!=blocks.end())
        {
            auto it=found->second;
            if (it->bytes!=mesh.allocation()) return nullptr;
            recent.splice(recent.end(),recent,it);
            ++stats.hits;
        }
        else
        {
            const Id n=mesh.allocation();
            if (n>capacity) return nullptr;
            while (n>capacity-used || recent.size()>=4096)
                if (!evict(true)) return nullptr;
            device.admit(n);
            auto it=recent.emplace(recent.end(),Block{mesh.revision,n,0,display,0,{}});
            try
            {
                blocks.emplace(mesh.revision,it);
                gl.CreateBuffers(1,&it->buffer);
                gl.NamedBufferStorage(it->buffer,GLsizeiptr(n),nullptr,0);
                Device::check("alpha mesh allocation");
                gl.CopyNamedBufferSubData(mesh.vertices,it->buffer,0,0,mesh.vertexBytes);
                gl.CopyNamedBufferSubData(mesh.indices,it->buffer,0,GLintptr(mesh.indexStart()),mesh.indexBytes);
                Device::check("alpha mesh transfer");
            }
            catch (...)
            {
                if (it->buffer) gl.DeleteBuffers(1,&it->buffer);
                blocks.erase(mesh.revision);
                recent.erase(it);
                throw;
            }
            device.account(n);
            used+=n;
            stats.peak=std::max(stats.peak,used);
            stats.bytes+=n;
            ++stats.copies;
        }
        auto& result=recent.back();
        result.last=device.timeline.next();
        result.display=display;
        return &result;
    }

    GLuint array(Block& block,const Mesh& mesh)
    {
        for (auto v:block.layouts) if (v.mask==mesh.mask) return v.vao;
        if (block.layouts.size()>=16) return 0;
        using Format=alpha_owned::Format;
        auto& entry=block.layouts.emplace_back(Layout{mesh.mask,0});
        gl.CreateVertexArrays(1,&entry.vao);
        const auto vao=entry.vao;
        try
        {
            for (GLuint i=0;i<mesh.attributes.size();++i)
            {
                const auto& a=mesh.attributes[i];
                if (a.format==Format::unused) continue;
                if (!a.stride || a.offset>=mesh.vertexBytes) throw std::invalid_argument("alpha attribute");
                gl.VertexArrayVertexBuffer(vao,i,block.buffer,a.offset,GLsizei(a.stride));
                gl.VertexArrayAttribBinding(vao,i,i);
                gl.EnableVertexArrayAttrib(vao,i);
                switch (a.format)
                {
                case Format::index: gl.VertexArrayAttribIFormat(vao,i,1,GL_UNSIGNED_INT,0); break;
                case Format::joints: gl.VertexArrayAttribIFormat(vao,i,4,GL_UNSIGNED_SHORT,0); break;
                case Format::color: gl.VertexArrayAttribFormat(vao,i,4,GL_UNSIGNED_BYTE,GL_TRUE,0); break;
                default: gl.VertexArrayAttribFormat(vao,i,GLint(a.format),GL_FLOAT,GL_FALSE,0); break;
                }
            }
            gl.VertexArrayElementBuffer(vao,block.buffer);
            Device::check("alpha vertex array");
        }
        catch (...)
        {
            if (vao) gl.DeleteVertexArrays(1,&entry.vao);
            block.layouts.pop_back();
            throw;
        }
        ++stats.arrays;
        return vao;
    }
public:
    struct Stats
    {
        Id copies{}, hits{}, bytes{}, peak{}, arrays{}, evictions{}, issued{}, declined{}, checks{}, mismatches{};
        Id uploads{}, reused{}, paletteBytes{}, busy{}, full{};
    } stats;

    explicit OwnedAlpha(Device& d,Id maxMeshBytes=128u<<20)
        :device(d),gl(d.gl),capacity(maxMeshBytes)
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
        for (int i=0;i<32 && evict(false);++i) {}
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

    bool submit(Id id,const Mesh& mesh,const Command& command,bool sample)
    {
        device.owner();
        if (!poses || !display || id!=display || !mesh.valid(command)) return false;
        auto* block=resident(mesh);
        if (!block) { ++stats.declined; return false; }
        const auto vao=array(*block,mesh);
        if (!vao) { ++stats.declined; return false; }
        Command local=command;
        local.firstIndex+=Word(mesh.indexStart()/command.indexBytes);
        gl.BindVertexArray(vao);
        if (sample)
        {
            GLint v{},e{},a{};
            gl.GetIntegeri_v(GL_VERTEX_BINDING_BUFFER,0,&v);
            glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING,&e);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&a);
            ++stats.checks;
            if (GLuint(v)!=block->buffer || GLuint(e)!=block->buffer || GLuint(a)!=vao ||
                block->buffer==mesh.vertices || block->buffer==mesh.indices)
            {
                ++stats.mismatches;
                gl.BindVertexArray(mesh.restoreArray);
                return false;
            }
        }
        const bool sent=device.submitAlpha(local);
        gl.BindVertexArray(mesh.restoreArray);
        stats.issued+=sent;
        return sent;
    }

    // Called after the display's last receipt has completed and before
    // closing its device. Do not query or delete names after context loss.
    void close()
    {
        device.owner();
        if (!poses) return;
        display=0;
        while (evict(true)) {}
        if (!recent.empty() || *std::max_element(std::begin(fence),std::end(fence))>device.timeline.completed())
            throw std::logic_error("alpha storage still active");
        gl.UnmapNamedBuffer(poses);
        gl.DeleteBuffers(1,&poses);
        poses=0;
        mapped=nullptr;
        device.stats.committed-=slots*slotBytes;
    }
};
}
