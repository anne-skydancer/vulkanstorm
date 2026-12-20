// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "m5_material.h"
#include "../../../experiments/llrender/core/alpha_owned.h"
#include "../../../experiments/llrender/core/alpha_stream.h"

class LLDrawInfo;
class LLGLSLShader;
class LLViewerTexture;
namespace render_extract::m5_alpha
{
// A single submission owns this table, including palette rejects. All
// viewer pointers expire at bind. Unwritten slots cannot inherit GL state.
class Bindings
{
    using Map = render::alpha_stream::Map;
    using Binding = render::alpha_stream::Binding;
    struct Slot { unsigned unit, selected; bool flat; };
    Slot slots[35]; // up to 32 indexed bases, then normal, packed, emission
    std::uint64_t present{};
    unsigned used{}, aliases{};
    static unsigned key(Map role,unsigned index);
    void submit(Map role,unsigned index,int unit,LLViewerTexture* texture,bool flat);
public:
    Material material;
    render::alpha_owned::Palette pose{};
    std::array<float,16> uv{};
    bool animated{};
    void animate(const float* matrix);
    void seed(LLGLSLShader& shader,unsigned value);
    void sampler(LLGLSLShader* shader,int uniform,LLViewerTexture* texture,bool flat=false);
    void base(unsigned unit,LLViewerTexture* texture);
    Binding result(Map role,unsigned index) const;
};
// Slot zero is shared with the viewer. Return its original range before
// any viewer palette work (including an interleaved emissive redraw).
class Palettes
{
    unsigned borrowed{}, active{};
    std::int64_t start{}, size{};
public:
    Palettes() = default;
    Palettes(const Palettes&)=delete;
    Palettes& operator=(const Palettes&)=delete;
    ~Palettes() { restore(); }
    bool bind(LLDrawInfo& draw,Bindings& batch);
    void restore() noexcept;
};
bool collecting() noexcept;
// Lives on the renderAlpha stack. Flush before changing any GL state.
struct Run
{
    static constexpr unsigned limit=32;
    render::alpha_owned::Draw draws[limit];
    LLDrawInfo* sources[limit];
    unsigned size{};
};
bool compatible(const LLDrawInfo&,const LLDrawInfo&,bool depth) noexcept;
void flush(Run&) noexcept;
// Viewer thread only, after palette acceptance and before setBuffer(). A true
// result owns this draw. Otherwise the caller must run its original path.
void begin() noexcept;
bool submit(unsigned phase, bool rigged, bool particle, LLDrawInfo& info,
            const Bindings* bindings, bool privateReplay,Run* run=nullptr) noexcept;
render::alpha_stream::Stats finish(bool completed) noexcept;

// Borrow for synchronous consumption within the active display, until
// the next begin or stop. No viewer objects or GL resources are retained.
const render::alpha_stream::Frame* latest() noexcept;
void stop() noexcept;
}
