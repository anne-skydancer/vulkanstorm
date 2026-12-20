// SPDX-License-Identifier: GPL-3.0-or-later
// Thin offline bridge to the device's production upload protocol. The
// caller owns the current WGL context and provides actual completion serials.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include "../../gl46/api.h"
#include "../../gl46/upload_ring.h"
#include "../../core/mesh_records.h"

namespace
{
using namespace render::gl46;
struct Dispatch : Api
{
    Dispatch()
    {
        if (!wglGetCurrentContext()) throw std::logic_error("no WGL context");
        load(wglGetProcAddress);
    }
    static std::size_t alignment()
    {
        GLint n{};
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT,&n);
        if(n<1 || n%4) throw std::logic_error("SSBO alignment");
        return std::size_t(n);
    }
};
struct Upload
{
    Dispatch gl;
    UploadRing<Dispatch> ring;
    explicit Upload(bool coherent):ring(gl,8u<<20,3,Dispatch::alignment(),coherent) {}
};
}

extern "C"
{
__declspec(dllexport) unsigned threshold() { return render::mesh_records::instanceThreshold; }
__declspec(dllexport) Upload* open_ring(int coherent, GLuint* name)
try
{
    auto* p=new Upload(coherent!=0);
    *name=p->ring.buffer();
    return p;
}
catch (...) { return nullptr; }

__declspec(dllexport) int write_rows(Upload* p, std::uint64_t completed, unsigned count,
                                    const void* const* arrays, const std::size_t* lengths,
                                    std::size_t* offsets)
try
{
    if (!p->ring.begin(completed)) return 0;
    for(unsigned i=0;i<count;++i) offsets[i]=p->ring.push(arrays[i],lengths[i]);
    p->ring.publish(GL_SHADER_STORAGE_BARRIER_BIT | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT |
                    GL_COMMAND_BARRIER_BIT);
    return 1;
}
catch (...) { return -1; }

__declspec(dllexport) bool submit(Upload* p, std::uint64_t serial)
try { p->ring.seal(serial); return true; }
catch (...) { return false; }

__declspec(dllexport) bool close_ring(Upload* p, std::uint64_t completed)
{
    bool ok=false;
    try { ok=p->ring.close(completed); }
    catch (...) { glFinish(); }
    delete p;
    return ok;
}
}
