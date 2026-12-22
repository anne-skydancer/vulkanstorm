// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <bit>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

// Shared CPU / Slang binary layout contract for Area 5 persistent record tables.
// No raw pointers, view indices, camera rows, mesh rows or texture slots may enter a
// persistent Placement or Look row: both are reused unchanged by every view of a display.
namespace render::mesh_records
{
inline constexpr std::uint32_t kInstanceThreshold = 256u;
inline constexpr std::uint32_t kSlabBytes = 16u * 1024u * 1024u;

struct alignas(16) Vec4f
{
    float x{}, y{}, z{}, w{};
    bool operator==(const Vec4f&) const noexcept = default;
};

struct alignas(16) Vec4u
{
    std::uint32_t x{}, y{}, z{}, w{};
    bool operator==(const Vec4u&) const noexcept = default;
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
    Vec4f model[4]{};      // 0..63:    object-to-region (or object-to-agent if kPlacementAgentSpace) columns
    Vec4f direction[3]{};  // 64..111:  inverse-transpose normal 3x3 columns
    Vec4f previous[4]{};   // 112..175: the model of the display before movedDisplay
    Vec4f scale{};         // 176..191: xyz = planar TexGen scale, w = reserved
    Vec4u meta{};          // 192..207: x = movedDisplay, y = continuityEpoch, z = objectSerial, w = flags

    bool operator==(const PlacementRecord& o) const noexcept
    {
        return std::memcmp(this, &o, sizeof(*this)) == 0;
    }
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
    Vec4f animation[4]{};  // 0..63:    4x4 texture animation matrix (identity when unanimated)
    Vec4f cosineMask{};    // 64..79:   non-PBR: cos(rot0..2), float(activeChannelMask); PBR: base.sx, base.sy, base.rot, bump.rot
    Vec4f sineBump{};      // 80..95:   non-PBR: sin(rot0..2), hasPrivateBump; PBR: orm.rot, emis.rot, emis.ox, emis.oy
    Vec4f transform[3]{};  // 96..143:  non-PBR: ch0..2 (sx, sy, ox, oy); PBR: packed base/bump/orm/emis offsets and scales
    Vec4u packed{};        // 144..159: x = tintRGBA8, y = glowRGBA8, z = LookFlags, w = rank | teOrdinal | shiny | bumpMode
    Vec4u extra{};         // 160..175: x = privateBumpUVStart, y = bit_cast<u32>(alphaCutoff), z = stochasticSeed, w = (face << 24) | objectSerial

    bool operator==(const LookRecord& o) const noexcept
    {
        return std::memcmp(this, &o, sizeof(*this)) == 0;
    }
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

inline constexpr std::uint32_t kPlacementsPerSlab = kSlabBytes / sizeof(PlacementRecord);
inline constexpr std::uint32_t kLooksPerSlab = kSlabBytes / sizeof(LookRecord);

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
static_assert(std::is_standard_layout_v<ShadingVertex> && sizeof(ShadingVertex) == 48);
static_assert(std::is_standard_layout_v<OriginalVertex> && sizeof(OriginalVertex) == 32);
static_assert(kPlacementsPerSlab == 80659u && kLooksPerSlab == 95325u);

// The layer rank (H21) lives in Look.packed.w. The alpha cutoff lives in Look.extra.y (never in a view block).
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

inline float lookAlphaCutoff(const LookRecord& look) noexcept
{
    return std::bit_cast<float>(look.extra.y);
}

// Batch compatibility key (H11, H21). Adjacent draws may share one indirect run only when the
// whole key compares equal, so a run never crosses a 16 MiB Placement/Look slab boundary (page-local
// row numbers would fetch another slab's row) or a glPolygonOffset layer-rank boundary.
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

// What the vertex stage reads (the Slang side states the same rule): the previous model when the row
// was written for the display being drawn (an A/B pair), the model otherwise (B/B). A mover that stops
// therefore needs no second write.
inline const Vec4f* previousModelFor(const PlacementRecord& row, std::uint32_t currentDisplay) noexcept
{
    return row.meta.x == currentDisplay ? row.previous : row.model;
}

// Builds the placement row of one part and says when it has to be written again.
// A change writes model = B, previous = the model of the previous display, movedDisplay = d. Two changes
// inside one display keep the earlier previous (the model that was last presented), and a display
// without a change writes nothing (the shader sees movedDisplay < currentDisplay and uses model).
struct PlacementInput
{
    std::array<float, 16> model{};   // four columns
    std::array<float, 12> normal{};  // three columns
    std::array<float, 3> scale{1.f, 1.f, 1.f};
    std::uint32_t objectSerial{};
    std::uint32_t flags{kPlacementValid};
};

class PlacementTracker
{
    PlacementRecord mRow{};
    bool mHas{false};

    static void load(Vec4f* dst, const float* src, std::size_t columns) noexcept
    {
        for (std::size_t c = 0; c < columns; ++c)
        {
            dst[c] = {src[4 * c + 0], src[4 * c + 1], src[4 * c + 2], src[4 * c + 3]};
        }
    }

public:
    bool hasRow() const noexcept { return mHas; }
    const PlacementRecord& row() const noexcept { return mRow; }

    // True when the row differs from the one already published and must be written again.
    bool update(const PlacementInput& in, std::uint32_t display, std::uint32_t epoch) noexcept
    {
        PlacementRecord next{};
        load(next.model, in.model.data(), 4);
        for (std::size_t c = 0; c < 3; ++c)
        {
            next.direction[c] = {in.normal[3 * c + 0], in.normal[3 * c + 1], in.normal[3 * c + 2], 0.f};
        }
        next.scale = {in.scale[0], in.scale[1], in.scale[2], 1.f};
        std::uint32_t flags = in.flags | kPlacementValid;

        if (!mHas || mRow.meta.y != epoch)
        {
            // First row, or history rejected (teleport, replacement, missed presentation): B/B.
            for (int c = 0; c < 4; ++c) next.previous[c] = next.model[c];
            next.meta = {0u, epoch, in.objectSerial, flags & ~std::uint32_t(kPlacementHasHistory)};
            mRow = next;
            mHas = true;
            return true;
        }

        bool modelChanged = false;
        // Compared bit for bit: a matrix with a NaN is never equal to itself and would be rewritten every frame.
        for (int c = 0; c < 4; ++c) modelChanged |= std::memcmp(&next.model[c], &mRow.model[c], sizeof(Vec4f)) != 0;

        if (modelChanged)
        {
            if (mRow.meta.x == display)
            {
                // Already moved during this display: keep the earlier previous.
                for (int c = 0; c < 4; ++c) next.previous[c] = mRow.previous[c];
            }
            else
            {
                for (int c = 0; c < 4; ++c) next.previous[c] = mRow.model[c];
            }
            next.meta = {display, epoch, in.objectSerial, flags | kPlacementHasHistory};
        }
        else
        {
            // Keep the history stamp: an A/B row of this display stays A/B, a settled one stays B/B.
            for (int c = 0; c < 4; ++c) next.previous[c] = mRow.previous[c];
            next.meta = {mRow.meta.x, epoch, in.objectSerial,
                         (flags & ~std::uint32_t(kPlacementHasHistory)) | (mRow.meta.w & kPlacementHasHistory)};
        }

        if (next == mRow)
        {
            return false;
        }
        mRow = next;
        return true;
    }
};
} // namespace render::mesh_records
