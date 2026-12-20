// SPDX-License-Identifier: GPL-3.0-or-later
// Drive the viewer's actual GL 4.6 comparator on pinned real position streams.
// The reference program, SSBO layout, mesh, placement and D24 oracle stay fixed.
#include "../gl46/context_win32.h"
#include "../gl46/sun_check.h"
#include <fstream>
#include <iostream>

using namespace render;
using namespace render::gl46;

namespace
{
template<class T>
void read(std::istream& in,T* out,std::size_t n=1)
{
    if (!in.read(reinterpret_cast<char*>(out),std::streamsize(n*sizeof(T))))
        throw std::runtime_error("short sun fixture");
}

using Count=std::uint64_t;
struct Totals { Count batches{}, covered{}, samples{}, different{}, pixels{}, faces{}; };

void replay(Context& gl,const char* variant,const char* shader)
{
    Device device(gl,96u<<20,1u<<20,true);
    SunCheck pass(device,wglGetProcAddress,shader);
    Totals sums[4]{};
    std::ifstream in("input.bin",std::ios::binary);
    sun::Batch b{0,0,512,512,{}};
    unsigned id=0;
    while (in.peek()!=std::char_traits<char>::eof())
    {
        ++b.display;
        unsigned n;
        read(in,&b.cascade);
        read(in,&n);
        if (!n || n>b.maxFaces || b.cascade>=4) throw std::runtime_error("invalid batch");
        b.faces.clear();
        for (unsigned i=0;i<n;++i)
        {
            auto& f=b.faces.emplace_back();
            f.key.face=++id;
            unsigned vertices,indices;
            read(in,&vertices);
            read(in,&indices);
            if (!vertices || vertices>b.maxVertices || !indices || indices>b.maxIndices)
                throw std::runtime_error("invalid face");
            read(in,f.state.relative.data(),16);
            read(in,f.state.clip.data(),16);
            f.positions.resize(vertices*4);
            f.baked.resize(vertices*4);
            f.indices.resize(indices);
            read(in,f.positions.data(),vertices*4);
            read(in,f.baked.data(),vertices*4);
            read(in,f.indices.data(),indices);
            f.reference=f.indices;
        }
        auto receipt=device.nextReceipt();
        if (!pass.submit(b)) throw std::runtime_error("submission failed");
        device.wait(receipt); // isolated test only
        auto result=pass.collect();
        if (!result || result->faces!=n) throw std::runtime_error("missing receipt");
        auto& t=sums[b.cascade];
        ++t.batches;
        t.faces+=n;
        t.samples+=result->samples;
        t.covered+=result->samples>0;
        t.pixels+=result->changed;
        t.different+=result->changed>0;
    }
    pass.close();
    device.close();
    if (!b.display || gl.errors || glGetError()!=GL_NO_ERROR)
        throw std::runtime_error("empty replay or GL error");
    for (unsigned i=0;i<4;++i)
    {
        auto& t=sums[i];
        std::cout << variant << ' ' << i << ' ' << t.batches << ' ' << t.covered << ' '
                  << t.faces << ' ' << t.samples << ' ' << t.different << ' ' << t.pixels << '\n';
    }
}
}

int main()
try
{
    Context gl;
    std::cout << glGetString(GL_RENDERER) << '\n' << glGetString(GL_VERSION) << '\n';
    std::ifstream in("control.vert",std::ios::binary);
    std::string source((std::istreambuf_iterator<char>(in)),{});
    if (source.empty()) throw std::runtime_error("missing precision control");
    replay(gl,"original",source.c_str());
    replay(gl,"candidate",sun_shader::project);
    return 0;
}
catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
