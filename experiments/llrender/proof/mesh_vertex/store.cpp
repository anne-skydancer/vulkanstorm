// SPDX-License-Identifier: GPL-3.0-or-later
// Native allocator for the Python GL proof. All caller buffers are borrowed
// synchronously. A successful callback means every stream has been copied.
#include "../../core/mesh_store.h"
#include <cstdio>

#ifdef _WIN32
#define API extern "C" __declspec(dllexport)
#else
#define API extern "C"
#endif

namespace
{
using namespace render::mesh;
struct Geometry
{
    Asset asset;
    Serial revision;
    Index lod, face, vertices, indices, width;
    const float *position, *shade, *weight, *original;
    const void* elements;
};
struct Location
{
    render::Handle handle;
    Index page, vertex, index, fresh;
};
using Writer=int (*)(const Location*);
static_assert(sizeof(Location)==32 && sizeof(Stats)==56);
static_assert(sizeof(Geometry)==88 && offsetof(Geometry,position)==48);
Location result(const Slice& s,bool fresh)
{
    return {s.handle,s.page,s.vertex,s.index,Index(fresh)};
}
struct Context
{
    Store store;
    char error[256]{};

    template<class Fn>
    int attempt(Fn fn) noexcept
    {
        try { fn(); return 0; }
        catch (const std::bad_alloc&) { return 1; }
        catch (const std::exception& e)
        {
            std::snprintf(error,sizeof(error),"%s",e.what());
        }
        catch (...) { std::snprintf(error,sizeof(error),"unknown store error"); }
        return 2;
    }
};
}

API Context* store_create(Serial epoch,Index pages) noexcept
{
    try { return new Context{Store(epoch,pages,true)}; }
    catch (...) { return nullptr; }
}
API void store_destroy(Context* c) noexcept { delete c; }
API const char* store_error(Context* c) noexcept { return c->error; }
API int store_put(Context* c,const Geometry* g,Writer write,Location* out) noexcept
{
    bool full=false;
    const auto status=c->attempt([&]{
        if (!g || !out || !g->position || !g->shade || !g->elements || (g->width!=2 && g->width!=4))
            throw std::invalid_argument("invalid geometry");
        const auto n=std::size_t(g->vertices);
        Source source{{g->position,n*4},{g->shade,n*12},{},{},{}};
        if (g->weight) source.weights={g->weight,n*4};
        if (g->original) source.original={g->original,n*8};
        if (g->width==2) source.narrow={static_cast<const std::uint16_t*>(g->elements),g->indices};
        else source.wide={static_cast<const std::uint32_t*>(g->elements),g->indices};
        bool fresh=false;
        auto slot=c->store.put({g->asset,g->lod,g->face},g->revision,source,[&](const Slice& s){
            fresh=true;
            const auto candidate=result(s,true);
            if (write && !write(&candidate)) throw std::runtime_error("upload cancelled");
        });
        if (slot) *out=result(*slot,fresh);
        else full=true;
    });
    return full?1:status;
}
API int store_touch(Context* c,const Location* r,Serial serial) noexcept
{
    return c->attempt([&]{ c->store.touch(r->handle,serial); });
}
API int store_remove(Context* c,const Location* r) noexcept
{
    return c->attempt([&]{ c->store.remove(r->handle); });
}
API int store_collect(Context* c,Serial serial) noexcept
{
    return c->attempt([&]{ c->store.collect(serial); });
}
API int store_stats(Context* c,Stats* stats) noexcept
{
    return c->attempt([&]{ *stats=c->store.stats(); });
}
