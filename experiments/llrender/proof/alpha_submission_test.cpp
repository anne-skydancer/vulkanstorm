// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gl46/context_win32.h"
#include "../gl46/device.h"

namespace
{
using namespace render;
using namespace alpha_stream;
using namespace alpha_submission;
void check(bool valid) { if (!valid) throw std::runtime_error("M5 transparent submission failed"); }

// Capture the exact Device call. The companion real shader differential
// checks both entry points on all eight samples before the temporal filter.
unsigned calls{};
GLenum recordedType{};
std::uintptr_t recordedOffset{};
bool wrong{};
void APIENTRY inspect(GLenum mode, GLsizei count, GLenum format, const void* first, GLint base)
{
    ++calls;
    recordedType=format;
    recordedOffset=reinterpret_cast<std::uintptr_t>(first);
    wrong|=mode!=GL_TRIANGLES || count!=6 || base!=0;
}

void run()
{
    gl46::Context gl;
    gl.DrawElementsBaseVertex=inspect;
    gl46::Device device(gl,12u<<20,1u<<20,true);
    Source source{11,22,71000,70000,140000,2,33,5,21};
    Draw d;
    auto& s=d.state;
    s.vertices=11; s.indices=22; s.attributes=7; s.indexBytes=2;
    d.firstIndex=7; d.count=6; d.start=5; d.end=203;
    std::vector<Texture> maps(2);
    maps[1].role=Map::normal;
    Command packet;
    auto admit=[&](Stage pass=Stage::total) { return prepare(packet,pass,d,source,33,maps); };
    auto reject=[&](Decline why,Stage pass=Stage::total) {
        const auto before=calls;
        check(admit(pass)==why && !packet.count && !device.submitAlpha(packet) && calls==before);
    };
    reject(Decline::binding);
    for (unsigned i=0;i<3;++i)
    {
        maps[0].bindings[i]={0,32,Route::grey};
        maps[1].bindings[i]=i==2 ? Binding{2,51,Route::flat} : Binding{0,0,Route::unused};
        check(admit(Stage(i))==Decline::none && device.submitAlpha(packet));
        check(calls==i+1 && recordedType==GL_UNSIGNED_SHORT && recordedOffset==14 && !wrong);
    }
    reject(Decline::state,Stage::residual);
    maps[0].role=Map::packed; reject(Decline::binding); maps[0].role=Map::base;
    s.particle=true; reject(Decline::state); s.particle=false;
    s.customBlend=true; reject(Decline::state); s.customBlend=false;
    source.vertices=42; reject(Decline::state); source.vertices=11;
    source.indices=42; reject(Decline::state); source.indices=22;
    source.program=42; reject(Decline::state); source.program=33;
    source.requiredAttributes=8; reject(Decline::state); source.requiredAttributes=5;
    maps[0].bindings[0]={0,0,Route::unused}; reject(Decline::binding);
    maps[0].bindings[0]={0,42,Route::direct};
    // A real batch can address texture 3 alone. Only explicit face
    // membership can certify that slots 0, 1 and 2 are unreferenced.
    check(!Texture::gap(0,0,4) && !Texture::gap(8,3,4) && !Texture::gap(8,4,4));
    check(!Texture::gap(8,0,3) && !Texture::gap(8,0,33) && !Texture::gap(1,0,1));
    check(Texture::gap(1u<<31,30,32) && !Texture::gap(1u<<31,31,32));
    auto saved=maps;
    maps.assign(4,Texture{});
    for (unsigned i=0;i<3;++i)
    {
        maps[i].indexedGap=Texture::gap(8,i,4);
        maps[i].bindings.fill({i,0,Route::unused});
        check(maps[i].available());
    }
    maps[3].bindings.fill({3,55,Route::direct});
    check(admit()==Decline::none && admit(Stage::depth)==Decline::none &&
          admit(Stage::accumulation)==Decline::none);
    maps[1].indexedGap=false;
    check(!maps[1].available()); reject(Decline::binding);
    maps[1].indexedGap=true;
    maps[1].bindings[1].unit=2;
    check(!maps[1].available());
    maps[1].bindings[1].unit=1;
    maps[1].bindings[0].name=99;
    check(!maps[1].available()); reject(Decline::binding);
    maps[1].bindings[0].name=0;
    maps.pop_back(); reject(Decline::binding);
    maps=saved;
    d.count=5; reject(Decline::range); d.count=6;
    d.start=204; reject(Decline::range); d.start=5;
    d.end=71000; reject(Decline::range); d.end=70001;
    d.firstIndex=0xffffffffu; reject(Decline::range);
    d.firstIndex=69995; reject(Decline::range);
    d.firstIndex=69994;
    s.indexBytes=4; reject(Decline::range);
    source.elementBytes=4; reject(Decline::range);
    source.indexCapacityBytes=280000;
    s.rigged=true; reject(Decline::pose);
    s.poseKnown=true; s.poseFrame=20; reject(Decline::pose);
    s.poseFrame=21;
    check(admit()==Decline::none && device.submitAlpha(packet));
    check(recordedType==GL_UNSIGNED_INT && recordedOffset==279976 && !wrong && calls==4);
    bool foreign{};
    std::thread worker([&] { foreign=device.submitAlpha(packet); });
    worker.join();
    check(!foreign && calls==4);
    device.close();
    check(!device.submitAlpha(packet) && calls==4 && !gl.errors && glGetError()==GL_NO_ERROR);
}
}

int main()
{
    try
    {
        run();
        std::cout << "PASS M5 transparent indexed submission, U16/U32, three stages, pose, bounds and owner\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
