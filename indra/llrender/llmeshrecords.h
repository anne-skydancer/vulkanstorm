// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <type_traits>

// Shared CPU / Slang binary layout contract for Area 5 MeshStore rendering.
// No raw pointers or view-specific indices may enter persistent Placement or Look rows.
namespace render::mesh_records
{
inline constexpr std::uint32_t kInstanceThreshold = 256u;
inline constexpr std::uint32_t kSlabBytes = 16u * 1024u * 1024u;
inline constexpr std::uint32_t kMaxViewRegions = 16u;

// Selection on a compatibility buffer has the untransformed PBR UV.
// Apply the same centred rotation, scale and offset as the former CPU
// xform, using the existing highlight shader's column-major texture matrix.
inline std::array<float, 16> selectionMatrix(float sx, float sy, float ox, float oy, float angle) noexcept
{
    const float c = std::cos(angle), s = std::sin(angle);
    return {sx * c, -sy * s, 0.f, 0.f,
            sx * s,  sy * c, 0.f, 0.f,
            0.f, 0.f, 1.f, 0.f,
            ox + .5f - .5f * sx * (c + s), oy + .5f - .5f * sy * (c - s), 0.f, 1.f};
}

// Packed weights use a local palette ordinal in the integer part and a
// coefficient in the fraction. Match scrubSkinWeights before the same data
// reaches the display and previous-pose shaders. Never truncate a real skin
// with more joints than this shader supports.
inline bool remapWeight(float packed, std::size_t count, std::size_t limit, float& result) noexcept
{
    if (!count || count > limit || !std::isfinite(packed) || packed < 0.f) return false;
    if (packed < static_cast<float>(count))
    {
        result = packed;
        return true;
    }
    result = static_cast<float>(count - 1) + (packed - std::floor(packed));
    return true;
}

// Only new mesh bytes consume this allowance. A group rebuild, reflection or
// shadow view in the same display must see what the outer preparation spent.
class DisplaySliceBudget
{
    std::uint32_t mDisplay{};
    std::size_t mSlices{};
    std::size_t mBytes{};
public:
    static constexpr std::size_t maxSlices = 64;
    static constexpr std::size_t maxBytes = 4u << 20; // one primary upload slot

    void begin(std::uint32_t display) noexcept
    {
        if (display != mDisplay)
        {
            mDisplay = display;
            mSlices = mBytes = 0;
        }
    }

    bool admits(std::size_t bytes) const noexcept
    {
        // A single valid face can exceed one slot. Admit it alone so an
        // otherwise empty display cannot permanently starve this request.
        return mSlices == 0 || (mSlices < maxSlices && mBytes < maxBytes && bytes <= maxBytes - mBytes);
    }

    void charge(std::size_t bytes) noexcept { ++mSlices; mBytes += bytes; }
    std::size_t slices() const noexcept { return mSlices; }
    std::size_t bytes() const noexcept { return mBytes; }
};

enum class VertexRoute { Unavailable, Pull, Stream };

constexpr VertexRoute vertexRoute(std::uint32_t vertices, bool pull, bool stream) noexcept
{
    if (!vertices) return VertexRoute::Unavailable;
    if (vertices < kInstanceThreshold && pull) return VertexRoute::Pull;
    return stream ? VertexRoute::Stream : VertexRoute::Unavailable;
}

// One order per instance. Larger homogeneous runs resume at this boundary.
inline constexpr std::size_t kMaxOrderRun = 4096;

struct alignas(16) Vec4f
{
    float x{}, y{}, z{}, w{};
};

struct alignas(16) Vec4u
{
    std::uint32_t x{}, y{}, z{}, w{};
};

static_assert(sizeof(Vec4f) == 16 && sizeof(Vec4u) == 16);

// PlacementRecord.meta.w flags
enum PlacementFlags : std::uint32_t
{
    kPlacementValid      = 1u << 0,
    kPlacementAgentSpace = 1u << 1,
    kPlacementHasHistory = 1u << 2,
    kPlacementActive     = 1u << 3,
};

// One persistent 208-byte row per independently moving part (prim or glTF node).
// Shared across all faces of the part and reused unchanged across every view.
struct alignas(16) PlacementRecord
{
    Vec4f model[4]{};      // 0..63:   object-to-region (or object-to-agent if kPlacementAgentSpace) columns
    Vec4f direction[3]{};  // 64..111: inverse-transpose normal 3x3 columns
    Vec4f previous[4]{};   // 112..175: prior display's model[4] when moved on movedDisplay
    Vec4f scale{};         // 176..191: xyz = planar TexGen scale, w = reserved
    Vec4u meta{};          // 192..207: x = movedDisplay, y = continuityEpoch, z = objectSerial, w = flags
};

// LookRecord.packed.z flags
enum LookFlags : std::uint32_t
{
    kLookRigged        = 1u << 0,
    kLookPlanar        = 1u << 1,
    kLookTexAnim       = 1u << 2,
    kLookMultiUV       = 1u << 3,
    kLookIsPbr         = 1u << 4,
    kLookFullbright    = 1u << 5,
    kLookDoubleSided   = 1u << 6,
    kLookHasMedia      = 1u << 7,
    kLookPrivateBumpUV = 1u << 8,
    kLookAlphaMask     = 1u << 9,
    kLookAlphaBlend    = 1u << 10,
};

// One persistent 176-byte row per face.
struct alignas(16) LookRecord
{
    Vec4f animation[4]{};  // 0..63:   4x4 texture animation matrix (identity when unanimated)
    Vec4f cosineMask{};    // 64..79:  non-PBR: cos(rot0..2), float(activeChannelMask); PBR: base.sx, base.sy, base.rot, bump.rot
    Vec4f sineBump{};      // 80..95:  non-PBR: sin(rot0..2), hasPrivateBump; PBR: orm.rot, emis.rot, emis.ox, emis.oy
    Vec4f transform[3]{};  // 96..143: non-PBR: ch0..2 (sx, sy, ox, oy); PBR: packed base/bump/orm/emis offsets & scales
    Vec4u packed{};        // 144..159: x = tintRGBA8, y = glowRGBA8, z = LookFlags, w = rank|teOrdinal|shiny|bumpMode
    Vec4u extra{};         // 160..175: x = privateBumpUVStart, y = bit_cast<u32>(alphaCutoff), z = stochasticSeed, w = (face<<24)|objectSerial
};

struct alignas(16) ShadingVertex
{
    Vec4f normal{};
    Vec4f tangent{};
    Vec4f uv{};
};

struct alignas(16) OriginalVertex
{
    Vec4f position{};
    Vec4f normal{};
};

// Per-instance divisor-1 VAO stream (32 bytes = 2 normalized RGBA8 + 6 uint32).
// Fed via Order[cmd.baseInstance + gl_InstanceID] without gl_DrawID dependency.
struct alignas(16) OrderRecord
{
    std::uint8_t  tint[4]{255, 255, 255, 255};
    std::uint8_t  glow[4]{0, 0, 0, 0};
    std::uint32_t placementRow{};         // Page-local row in bound Placement slab
    std::uint32_t lookRow{};              // Page-local row in bound Look slab
    std::uint32_t firstVertex{};          // Slice start vertex in bound MeshStore page
    std::uint32_t texSlotAndRegion{};     // bits 0..7: texSlot, bits 8..15: regionSlot, bits 16..31: drawFlags
    std::uint32_t firstSourceTriangle{};  // H19: 0-based triangle offset in source face
    std::uint32_t firstTriangleInDraw{};  // H19: 0-based triangle offset in current command
};

// Per-view UBO at slot 8 (std140-aligned). Slot 0 of region arrays is agent-space camera view.
// Flat 1D Vec4f arrays avoid a glslang 16.6 SPIR-V emitter crash on 2D arrays in std140 UBOs.
// Per-run scalars (minimum_alpha, shadow_target_width, highlight_channel) are plain program uniforms
// so this block is uploaded once per camera / shadow cascade / lamp / probe view.
struct alignas(16) MeshViewBlock
{
    Vec4f projection[4]{};
    Vec4f regionModelView[kMaxViewRegions * 4u]{};
    Vec4f regionCombined[kMaxViewRegions * 4u]{};
    Vec4f regionNormal[kMaxViewRegions * 3u]{};
    Vec4u viewMeta{};   // x = currentDisplay, y = motionValid, z = reserved, w = flags
    Vec4f viewParams{}; // x = reserved, y = nearClip, z = reserved, w = reserved
};

inline constexpr std::uint32_t kPlacementsPerSlab = kSlabBytes / sizeof(PlacementRecord);
inline constexpr std::uint32_t kLooksPerSlab = kSlabBytes / sizeof(LookRecord);
inline constexpr std::uint32_t kPrivateUVsPerSlab = kSlabBytes / (2u * sizeof(float));

static_assert(std::is_standard_layout_v<PlacementRecord> && sizeof(PlacementRecord) == 208 &&
              offsetof(PlacementRecord, model) == 0 &&
              offsetof(PlacementRecord, direction) == 64 &&
              offsetof(PlacementRecord, previous) == 112 &&
              offsetof(PlacementRecord, scale) == 176 &&
              offsetof(PlacementRecord, meta) == 192);
static_assert(std::is_standard_layout_v<LookRecord> && sizeof(LookRecord) == 176 &&
              offsetof(LookRecord, animation) == 0 &&
              offsetof(LookRecord, cosineMask) == 64 &&
              offsetof(LookRecord, sineBump) == 80 &&
              offsetof(LookRecord, transform) == 96 &&
              offsetof(LookRecord, packed) == 144 &&
              offsetof(LookRecord, extra) == 160);
static_assert(std::is_standard_layout_v<ShadingVertex> && sizeof(ShadingVertex) == 48 &&
              offsetof(ShadingVertex, normal) == 0 &&
              offsetof(ShadingVertex, tangent) == 16 &&
              offsetof(ShadingVertex, uv) == 32);
static_assert(std::is_standard_layout_v<OriginalVertex> && sizeof(OriginalVertex) == 32 &&
              offsetof(OriginalVertex, position) == 0 &&
              offsetof(OriginalVertex, normal) == 16);
static_assert(std::is_standard_layout_v<OrderRecord> && sizeof(OrderRecord) == 32 &&
              offsetof(OrderRecord, tint) == 0 &&
              offsetof(OrderRecord, glow) == 4 &&
              offsetof(OrderRecord, placementRow) == 8 &&
              offsetof(OrderRecord, lookRow) == 12 &&
              offsetof(OrderRecord, firstVertex) == 16 &&
              offsetof(OrderRecord, texSlotAndRegion) == 20 &&
              offsetof(OrderRecord, firstSourceTriangle) == 24 &&
              offsetof(OrderRecord, firstTriangleInDraw) == 28);
static_assert(std::is_standard_layout_v<MeshViewBlock> && sizeof(MeshViewBlock) % 16 == 0);
static_assert(kPlacementsPerSlab == 80659u && kLooksPerSlab == 95325u);

constexpr std::uint32_t packLookRankMeta(std::uint8_t stochasticRank,
                                         std::uint8_t teOrdinal,
                                         std::uint8_t shiny,
                                         std::uint8_t bumpMode) noexcept
{
    return (std::uint32_t(stochasticRank) & 0x7u) |
           (std::uint32_t(teOrdinal) << 8) |
           ((std::uint32_t(shiny) & 0x3u) << 16) |
           (std::uint32_t(bumpMode) << 24);
}

constexpr std::uint8_t unpackStochasticRank(std::uint32_t packedW) noexcept
{
    return static_cast<std::uint8_t>(packedW & 0x7u);
}

constexpr std::uint8_t unpackTeOrdinal(std::uint32_t packedW) noexcept
{
    return static_cast<std::uint8_t>((packedW >> 8) & 0xFFu);
}

constexpr std::uint32_t packTexSlotAndRegion(std::uint8_t texSlot,
                                             std::uint8_t regionSlot,
                                             std::uint16_t drawFlags = 0) noexcept
{
    return std::uint32_t(texSlot) |
           (std::uint32_t(regionSlot) << 8) |
           (std::uint32_t(drawFlags) << 16);
}

// H19: Exact mid-face split stochastic triangle ordinal (both arguments in triangles).
constexpr std::uint32_t sourcePrimitiveOrdinal(std::uint32_t firstSourceTriangle,
                                               std::uint32_t firstTriangleInDraw,
                                               std::uint32_t glPrimitiveId) noexcept
{
    return firstSourceTriangle + (glPrimitiveId - firstTriangleInDraw);
}

// Pack 4 PBR KHR_texture_transform channels (base, normal, orm, emissive) into LookRecord's 20-float window.
struct PbrChannelUv
{
    float scaleX{1.f}, scaleY{1.f}, rotation{0.f}, offsetX{0.f}, offsetY{0.f};
};

inline void packPbrTransforms(LookRecord& look, const std::array<PbrChannelUv, 4>& ch) noexcept
{
    look.cosineMask = {ch[0].scaleX, ch[0].scaleY, ch[0].rotation, ch[1].rotation};
    look.sineBump = {ch[2].rotation, ch[3].rotation, ch[3].offsetX, ch[3].offsetY};
    look.transform[0] = {ch[0].offsetX, ch[0].offsetY, ch[1].scaleX, ch[1].scaleY};
    look.transform[1] = {ch[1].offsetX, ch[1].offsetY, ch[2].scaleX, ch[2].scaleY};
    look.transform[2] = {ch[2].offsetX, ch[2].offsetY, ch[3].scaleX, ch[3].scaleY};
}

inline std::array<PbrChannelUv, 4> unpackPbrTransforms(const LookRecord& look) noexcept
{
    return {{
        {look.cosineMask.x, look.cosineMask.y, look.cosineMask.z, look.transform[0].x, look.transform[0].y},
        {look.transform[0].z, look.transform[0].w, look.cosineMask.w, look.transform[1].x, look.transform[1].y},
        {look.transform[1].z, look.transform[1].w, look.sineBump.x, look.transform[2].x, look.transform[2].y},
        {look.transform[2].z, look.transform[2].w, look.sineBump.y, look.sineBump.z, look.sineBump.w},
    }};
}

// H11 & H21: Multi-slab and layer-rank batch compatibility key.
// Adjacent draws may share one indirect run only when their BatchKey compares equal.
struct BatchKey
{
    std::uint32_t program{};
    bool pulledRoute{};
    std::uint32_t meshPage{};
    std::uint32_t placementPage{};
    std::uint32_t lookPage{};
    std::uint32_t auxStreamPage{};
    std::uint8_t indexBytes{2};
    std::uint8_t stochasticRank{};
    std::uint32_t usedSlotMask{};
    std::uint64_t stateGroup{};

    auto operator<=>(const BatchKey&) const = default;
};
} // namespace render::mesh_records
