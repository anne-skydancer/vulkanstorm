// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../core/resource_plan.h"
#include <vulkan/vulkan.h>

namespace render::vk
{
// Vulkan 1.3, synchronization2 enabled. A single graphics/compute queue,
// barriers between passes, and one handle per physical allocation.
struct Buffer
{
    VkBuffer handle;
    VkDeviceSize bytes;
};

struct Image
{
    VkImage handle;
    VkImageAspectFlagBits aspect;
    std::uint32_t layers, mips;
};

struct Bindings
{
    std::unordered_map<sync::Id, Buffer> buffers;
    std::unordered_map<sync::Id, Image> images;
};

inline VkPipelineStageFlags2 stages(sync::Stage stage)
{
    using sync::Stage;
    switch (stage)
    {
    case Stage::transfer: return VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    case Stage::vertexInput: return VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
    case Stage::indirect: return VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
    case Stage::vertex: return VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
    case Stage::fragment: return VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    case Stage::compute: return VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    case Stage::colorOutput: return VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    case Stage::depthTests: return VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                   VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    }
    throw std::invalid_argument("unknown Vulkan stage");
}

inline VkAccessFlags2 accessMask(sync::Access access)
{
    using sync::Access;
    switch (access)
    {
    case Access::transferRead: return VK_ACCESS_2_TRANSFER_READ_BIT;
    case Access::transferWrite: return VK_ACCESS_2_TRANSFER_WRITE_BIT;
    case Access::vertex: return VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
    case Access::index: return VK_ACCESS_2_INDEX_READ_BIT;
    case Access::indirect: return VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
    case Access::uniform: return VK_ACCESS_2_UNIFORM_READ_BIT;
    case Access::sample: return VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    case Access::storageRead: return VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    case Access::storageWrite: return VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    case Access::colorWrite: return VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    case Access::colorAccumulate: return VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    case Access::depthWrite: return VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }
    throw std::invalid_argument("unknown Vulkan access");
}

inline VkImageLayout layout(sync::Layout value, VkImageAspectFlagBits aspect)
{
    using sync::Layout;
    switch (value)
    {
    case Layout::undefined: return VK_IMAGE_LAYOUT_UNDEFINED;
    case Layout::transferSrc: return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    case Layout::transferDst: return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    case Layout::shaderRead: return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    case Layout::general: return VK_IMAGE_LAYOUT_GENERAL;
    case Layout::color:
        if (aspect==VK_IMAGE_ASPECT_COLOR_BIT) return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        break;
    case Layout::depth:
        if (aspect==VK_IMAGE_ASPECT_DEPTH_BIT) return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        break;
    case Layout::buffer: break;
    }
    throw std::invalid_argument("incompatible image layout or aspect");
}

struct Batch
{
    std::vector<VkBufferMemoryBarrier2> buffers;
    std::vector<VkImageMemoryBarrier2> images;

    void record(VkCommandBuffer command) const
    {
        if (buffers.empty() && images.empty()) return;
        if (buffers.size()>UINT32_MAX || images.size()>UINT32_MAX)
            throw std::length_error("too many synchronization barriers");
        VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        info.bufferMemoryBarrierCount = static_cast<std::uint32_t>(buffers.size());
        info.pBufferMemoryBarriers = buffers.data();
        info.imageMemoryBarrierCount = static_cast<std::uint32_t>(images.size());
        info.pImageMemoryBarriers = images.data();
        vkCmdPipelineBarrier2(command,&info);
    }
};

namespace detail
{
template<class Barrier>
inline void include(Barrier& barrier, const sync::Edge& edge)
{
    barrier.srcStageMask |= stages(edge.before.stage);
    barrier.srcAccessMask |= accessMask(edge.before.access);
    barrier.dstStageMask |= stages(edge.after.stage);
    barrier.dstAccessMask |= accessMask(edge.after.access);
}

inline VkImageMemoryBarrier2 imageBarrier(const Bindings& bindings, const sync::Range& r,
                                          sync::Layout before, sync::Layout after)
{
    const auto& image = bindings.images.at(r.id);
    if (!image.handle || r.kind!=sync::Kind::image ||
        (image.aspect!=VK_IMAGE_ASPECT_DEPTH_BIT && image.aspect!=VK_IMAGE_ASPECT_COLOR_BIT) ||
        !r.size || r.offset>=image.layers || r.size>image.layers-r.offset ||
        !r.mips || r.mip>=image.mips || r.mips>image.mips-r.mip)
        throw std::invalid_argument("invalid Vulkan image view");
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image.handle;
    b.subresourceRange = {static_cast<VkImageAspectFlags>(image.aspect),r.mip,r.mips,
                         static_cast<std::uint32_t>(r.offset),
                         static_cast<std::uint32_t>(r.size)};
    b.oldLayout = layout(before,image.aspect);
    b.newLayout = layout(after,image.aspect);
    return b;
}
} // namespace detail

inline Batch lower(const sync::Step& step, const Bindings& bindings)
{
    Batch result;
    // Exactly one transition per affected region. Subsequent overlapping
    // reads in this pass can add destination stages to a larger transition.
    for (const auto& t : step.transitions)
    {
        auto b = detail::imageBarrier(bindings,t.range,t.before,t.after);
        b.dstStageMask = stages(t.destination.stage);
        b.dstAccessMask = accessMask(t.destination.access);
        result.images.push_back(b);
    }
    for (const auto& edge : step.edges)
    {
        const auto& r = edge.range;
        if (r.kind==sync::Kind::buffer)
        {
            const auto& buffer = bindings.buffers.at(r.id);
            if (!buffer.handle || !r.size || r.offset>=buffer.bytes || r.size>buffer.bytes-r.offset)
                throw std::invalid_argument("invalid Vulkan buffer view");
            VkBufferMemoryBarrier2 b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.buffer = buffer.handle;
            b.offset = r.offset;
            b.size = r.size;
            detail::include(b,edge);
            result.buffers.push_back(b);
            continue;
        }
        std::size_t i = 0;
        for (; i<step.transitions.size(); ++i)
        {
            const auto& t = step.transitions[i].range;
            if (t.id==r.id && t.offset<=r.offset && t.offset+t.size>=r.offset+r.size &&
                t.mip<=r.mip && t.mip+t.mips>=r.mip+r.mips) break;
        }
        if (i<step.transitions.size())
        {
            detail::include(result.images[i],edge);
            continue;
        }
        // A memory dependency with no transition must preserve the CURRENT
        // layout, which can differ from that of the original writer.
        const auto& image = bindings.images.at(r.id);
        const auto current = sync::detail::validate({r,edge.after.version,edge.after.stage,edge.after.access},
                                                   sync::Range::image(r.id,0,image.layers,0,image.mips));
        auto b = detail::imageBarrier(bindings,r,current,current);
        detail::include(b,edge);
        result.images.push_back(b);
    }
    return result;
}
} // namespace render::vk
