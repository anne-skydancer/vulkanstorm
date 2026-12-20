// SPDX-License-Identifier: GPL-3.0-or-later
// Compile the actual display binder against a deliberately hostile unit cache.
#include "../../../indra/newview/render_extract/m5_alpha.h"
#include <cassert>
#include <iostream>

constexpr unsigned LL_NUM_TEXTURE_LAYERS=32;
struct LLShaderMgr { enum { DIFFUSE_MAP,BUMP_MAP,SPECULAR_MAP,EMISSIVE_MAP }; };
struct Image { LLViewerTexture* p{}; LLViewerTexture* get() const { return p; } };
class LLViewerTexture
{
public:
    unsigned name{}, fallback{};
    bool hasGLTexture() const { return name!=0; }
    unsigned getTexName() const { return name; }
    inline static Image sNullImagep;
};
class LLViewerFetchedTexture { public: inline static Image sDefaultImagep; };
class LLTexUnit
{
public:
    enum { TT_TEXTURE, TT_OTHER };
    unsigned bound{}, calls{}, type{};
    void bindFast(LLViewerTexture* t)
    {
        ++calls;
        bound=t->name ? t->name : t->fallback;
        type=TT_TEXTURE;
    }
    unsigned getCurrType() const { return type; }
    unsigned getCurrTexture() const { return bound; }
};
struct Units
{
    std::array<LLTexUnit,LL_NUM_TEXTURE_LAYERS+1> units{};
    LLTexUnit* getTexUnit(unsigned id) { return &units.at(id); }
} gGL;
class LLGLSLShader
{
public:
    std::vector<int> mTexture{6,5,4,3};
    unsigned bypass{};
    int getTextureChannel(int id) { return mTexture.at(id); }
    void bindTexture(int,LLViewerTexture*) { ++bypass; }
};

namespace render_extract::m5_alpha
{
using namespace render::alpha_stream;
#include "binder.inc"
}

using namespace render::alpha_stream;
using render_extract::m5_alpha::Bindings;
int main()
{
    LLViewerTexture grey{21}, second{23}, media{117}, flat{90}, pending{0,21};
    LLViewerFetchedTexture::sDefaultImagep.p=&grey;
    LLViewerTexture::sNullImagep.p=&second;
    LLGLSLShader shader;
    Bindings maps;
    maps.sampler(&shader,0,&media);
    maps.sampler(&shader,1,&flat,true);
    maps.sampler(&shader,2,&pending);
    maps.sampler(&shader,3,&media);
    assert(maps.result(Map::base,0)==(Binding{6,117,Route::direct}));
    assert(maps.result(Map::emissive,0)==(Binding{3,117,Route::direct}));
    assert(maps.result(Map::normal,0)==(Binding{5,90,Route::flat}));
    assert(maps.result(Map::packed,0)==(Binding{4,21,Route::grey}));
    for (unsigned i=3;i<7;++i) assert(gGL.units[i].calls==1);
    // Stale unit, target change, sparse hole, alias, missing shader input.
    gGL.units[6].bound=21;
    assert(maps.result(Map::base,0).route==Route::unresolved);
    gGL.units[5].type=LLTexUnit::TT_OTHER;
    assert(maps.result(Map::normal,0).route==Route::unresolved);
    Bindings empty;
    assert(empty.result(Map::packed,0).route==Route::unresolved);
    assert(empty.result(Map::base,32).route==Route::unresolved);
    shader.mTexture={2,-1,2};
    empty.sampler(&shader,1,&flat);
    assert(empty.result(Map::normal,0).route==Route::unused);
    empty.sampler(&shader,3,&media);
    assert(shader.bypass==1 && empty.result(Map::emissive,0).route==Route::unresolved);
    empty.base(2,&media);
    empty.sampler(&shader,2,&media);
    assert(empty.result(Map::base,2).route==Route::unresolved);
    assert(empty.result(Map::packed,0).route==Route::unresolved);
    assert(empty.result(Map::base,1).route==Route::unresolved);
    pending.fallback=23;
    empty.base(31,&pending);
    assert(empty.result(Map::base,31).route==Route::nullImage);
    pending.fallback=17;
    empty.base(0,&pending);
    assert(empty.result(Map::base,0).route==Route::unresolved);
    assert(Binding::observed(3,0,0,0,0,false).route==Route::unresolved);

    Recorder r;
    Draw d;
    d.state.vertices=1; d.state.indices=2; d.state.indexBytes=2;
    d.count=3; d.end=2;
    Texture t;
    t.asset=51;
    for (unsigned attempt=0;attempt<5;++attempt)
    {
        r.begin({attempt+1,60,40,8,1,7});
        for (unsigned pass=0;pass<3;++pass)
        {
            t.bindings={};
            pending.fallback=21;
            pending.name=attempt==1 ? 83u : 0u;
            t.name=pending.name;
            Bindings batch;
            batch.base(pass,&pending);
            t.bindings[pass]=batch.result(Map::base,pass);
            if (attempt==2 && pass==1) t.bindings[pass]={};
            if (attempt==3 && pass==1) t.bindings[pass]={1,23,Route::nullImage};
            if (attempt==4 && pass==2) ++t.asset;
            r.record(Stage(pass),d,21+pass,{&t,1});
        }
        const auto stats=r.finish(true);
        assert(!r.latest(attempt));
        if (attempt==4)
        {
            assert(!stats.consistent && !r.latest(5));
            continue;
        }
        assert(stats.consistent && stats.commands==1 && stats.ready==(attempt<2));
        assert(stats.fallback==(attempt==0) && stats.blocked==(attempt>=2));
        const auto& f=*r.latest(attempt+1);
        const auto& map=f.maps(f.draws[0]).front();
        assert(map.asset==51 && map.name==pending.name);
        assert(map.bindings[2].unit==2 && map.bindings[2].name==(attempt==1 ? 83u : 21u));
    }
    std::cout << "PASS M5 live texture binder and three-phase publication\n";
}
