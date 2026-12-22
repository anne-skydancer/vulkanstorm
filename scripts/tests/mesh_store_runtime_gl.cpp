// SPDX-License-Identifier: GPL-3.0-or-later
// Loaded on the GL context of area5_gpu_parity_gl.py. The fixture supplies
// only the GL entry points and a busy indirect queue. All allocations, VAOs,
// upload, command validation, draw and retirement go through GlMeshRuntime.
#include "llmeshgl46.h"

namespace
{
using namespace render::mesh;
using namespace render::mesh_records;
struct Busy
{
    static IndirectCommand commandPrototype() { return {}; }
    unsigned attempts{};
    bool issue(const IndirectCommand*, unsigned, GLenum, std::uint64_t)
    {
        ++attempts;
        return false;
    }
};
}

#if defined(_WIN32)
#define TEST_API extern "C" __declspec(dllexport)
#else
#define TEST_API extern "C"
#endif

#define VERIFY(test) do { if (!(test)) return __LINE__; } while (false)

TEST_API int drawBusy(const float* pos, const float* shade, const std::uint16_t* indices,
                      unsigned vertices, unsigned count, const void* viewBytes, const void* placeBytes,
                      const void* lookBytes, const void* orderBytes, unsigned pulled)
{
    using namespace llgeometry::gl46;
    GlMeshRuntime runtime(1);
    VERIFY(runtime.open());
    // Simulate three outstanding displays. No artificial fence completion or
    // synchronization before the direct draws. The fourth display has no slot.
    for (unsigned frame = 1; frame <= 3; ++frame)
    {
        runtime.beginDisplay(0);
        auto& ring = runtime.orderViewRing();
        VERIFY(ring.allocate(8u << 20, 32, false));
        VERIFY(ring.allocate(4u << 20, 32, true));
        auto& dirty = runtime.dirtyRowRing();
        VERIFY(dirty.allocate(4u << 20, 16, false));
        VERIFY(dirty.allocate(2u << 20, 16, true));
        runtime.sealDisplay(frame);
    }
    runtime.beginDisplay(0);
    MeshViewBlock view;
    PlacementRecord place;
    LookRecord look;
    OrderRecord order;
    std::memcpy(&view, viewBytes, sizeof(view));
    std::memcpy(&place, placeBytes, sizeof(place));
    std::memcpy(&look, lookBytes, sizeof(look));
    std::memcpy(&order, orderBytes, sizeof(order));
    auto p = runtime.placements().acquire(place);
    auto l = runtime.looks().acquire(look);
    VERIFY(p && l);
    VERIFY(!runtime.placements().isPublished(*p) && !runtime.looks().isPublished(*l));
    VERIFY(runtime.flushTablesBeforeFirstView());
    VERIFY(runtime.placements().isPublished(*p) && runtime.looks().isPublished(*l));
    VERIFY(runtime.lastFlushMetrics().spillBytes == sizeof(place) + sizeof(look));
    auto mesh = runtime.store().put(Key{}, 1,
        Source{{pos, vertices * 4}, {shade, vertices * 12}, {}, {indices, count}, {}, {}},
        [&](const Slice& slice, const PageBuffers& page)
        {
            glNamedBufferSubData(page.positions, slice.vertex * 16, vertices * 16, pos);
            glNamedBufferSubData(page.shading, slice.vertex * 48, vertices * 48, shade);
            glNamedBufferSubData(page.indices, slice.index * 2, count * 2, indices);
        });
    VERIFY(mesh);
    order.placementRow = p->row;
    order.lookRow = l->row;
    order.firstVertex = mesh->vertex;
    const auto charge = runtime.ledger().snapshot().committedBytes();
    std::array records{order, order};
    VERIFY(!runtime.uploadOrders(records, false) && !runtime.uploadViewBlock(view, false));
    auto v = runtime.uploadViewBlock(view);
    auto o = runtime.uploadOrders(records);
    VERIFY(o && v && o.fromReserve && o.buffer == v.buffer && o.baseInstance > 0);
    VERIFY(runtime.overflowAllocations() == 2);
    VERIFY(runtime.ledger().snapshot().committedBytes() == charge);
    BatchKey key{};
    key.pulledRoute = pulled != 0;
    key.indexBytes = 2;
    key.meshPage = mesh->page;
    key.placementPage = p->page;
    key.lookPage = l->page;
    auto first = mesh->makeCommand(o.baseInstance, 1, pulled);
    auto last = mesh->makeCommand(o.baseInstance + 1, 1, pulled);
    first.count = 120;
    last.firstIndex += 120;
    last.count -= 120;
    const std::array commands{first, last};
    Busy busy;
    int submitted = 0;
    auto issue = [&](GLuint buffer)
    {
        return runtime.issueBatch(&busy, 4, key, v, buffer, 0, false, false,
                                  commands.data(), 2, 0, [&] { ++submitted; });
    };
    VERIFY(!issue(0) && submitted == 0 && !busy.attempts);
    VERIFY(issue(o.buffer) && submitted == 1 && busy.attempts == 1);
    runtime.sealDisplay(4);
    runtime.close();
    VERIFY(runtime.ledger().snapshot().committedBytes() == 0);
    return 0;
}
