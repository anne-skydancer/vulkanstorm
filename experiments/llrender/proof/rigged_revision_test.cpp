// SPDX-License-Identifier: GPL-3.0-or-later
// No viewer headers, context, GL names, or access to a live buffer.
#include "../../../indra/llrender/llriggedrevision.h"
#include <cassert>
#include <iostream>
#include <thread>

class LLVertexBuffer {};
using namespace llriggedrevision::detail;

int main()
{
    // One bucket forces collisions without assumptions about pointer layout.
    Table<1> table;
    LLVertexBuffer buffers[6];
    auto* a = &buffers[0];
    const Layout layout{8,12,512,24,320};
    assert(layout.valid());
    for (const Layout& bad : {Layout{0,12,512,24,320}, Layout{65537,12,3000000,24,1200000},
                              Layout{8,0,512,0,320}, Layout{8,12,512,48,320},
                              Layout{8,12,512,24,321}, Layout{8,12,512,24,112},
                              Layout{8,12,447,24,320}, Layout{8,UINT32_MAX,512,UINT32_MAX-1,320},
                              Layout{8,12,UINT32_MAX,24,UINT32_MAX-15}})
    {
        table.allocate(a,bad);
        assert(!table.find(a));
    }
    assert(!table.find(nullptr));
    table.allocate(a,layout);
    auto* m = table.find(a);
    assert(m && !m->current());
    auto vertices = [&](Word first,Word last) { assert(m->upload(layout,false,first,last)); };
    auto indices = [&](Word first,Word last) { assert(m->upload(layout,true,first,last)); };
    auto finish = [&]() { table.finish(a,layout); return m->current(); };

    // LLFace-like uploads coalesced in stream order. The first call is
    // flush_vbo's dummy 0,0. A missing weight range is never trusted.
    m->map();
    m->begin();
    vertices(0,0);
    vertices(0,63);
    vertices(64,127);
    vertices(320,383);
    vertices(400,447);
    indices(0,11);
    indices(12,23);
    assert(!finish());
    m->map();
    m->begin();
    vertices(384,447);
    Token first = finish();
    assert(first);
    assert(m->current()==first);
    assert(finish()==first); // implicit flush followed by the regular flush

    m->map();
    assert(!m->current());
    m->begin();
    vertices(0,0);
    vertices(128,319); // unrelated UV/colour data
    vertices(448,511);
    assert(finish()==first);

    // Every partial edit withdraws the token immediately. Multiple edits
    // in the same upload share a single new token.
    for (int stream=0; stream<3; ++stream)
    {
        m->map();
        m->map();
        assert(!m->current());
        m->begin();
        if (stream==0) vertices(16,31);
        if (stream==1) vertices(416,431);
        if (stream==2) indices(6,7);
        assert(!m->current());
        const Token next = finish();
        assert(next>first);
        first = next;
    }

    // Only the explicit flush phase accepts mirror writes. The caller
    // retires this allocation on a direct write, malformed span or free.
    assert(!m->upload(layout,false,0,127));
    m->map();
    assert(!m->upload(layout,true,0,23));
    m->begin();
    assert(!m->upload(layout,true,0,24));
    assert(!m->upload(layout,false,0,512));
    assert(!m->upload(layout,false,12,11));
    table.forget(a);
    assert(!table.find(a));

    auto full = [&](const LLVertexBuffer* key) {
        table.allocate(key,layout);
        auto* entry = table.find(key);
        assert(entry && !entry->current());
        entry->map();
        entry->begin();
        assert(entry->upload(layout,false,0,511));
        assert(entry->upload(layout,true,0,23));
        table.finish(key,layout);
        return entry->current();
    };
    Token second = full(a);
    assert(second>first);
    for (int i=1;i<4;++i) assert(full(&buffers[i])>second);
    table.allocate(&buffers[4],layout);
    assert(!table.find(&buffers[4]) && table.find(a)->current()==second);
    std::thread worker([&] { table.forget(a); });
    worker.join();
    assert(!table.find(a));
    Token third = full(&buffers[4]);
    assert(third>second);
    table.reset();
    for (const auto& buffer : buffers) assert(!table.find(&buffer));
    assert(full(a)>third);
    Token exhausted = UINT64_MAX;
    m = table.find(a);
    m->map();
    m->begin();
    indices(0,1);
    m->finish(layout,exhausted);
    assert(!m->current() && exhausted==UINT64_MAX);
    std::cout << "Rigged mirror publication, edits, revocation and address reuse passed\n";
}
