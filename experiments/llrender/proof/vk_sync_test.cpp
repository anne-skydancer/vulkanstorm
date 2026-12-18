// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone Vulkan 1.3 single-queue test. No swapchain, viewer or shader tools.
#include "../vk/synchronization.h"
#include <array>
#include <iostream>

namespace
{
using namespace render::sync;
namespace vk = render::vk;

void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}
#define VK_OK(expr) check((expr)==VK_SUCCESS,#expr)

constexpr std::uint32_t width=8, layers=4, pixels=width*width*layers;
constexpr VkDeviceSize bytes=pixels*sizeof(float);
constexpr VkImageUsageFlags depthUsage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|
    VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;

struct Unsupported : std::runtime_error { using std::runtime_error::runtime_error; };

struct Instance
{
    VkInstance handle{};
    Instance()
    {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion=VK_API_VERSION_1_3;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo=&app;
        VK_OK(vkCreateInstance(&ci,nullptr,&handle));
    }
    ~Instance() { vkDestroyInstance(handle,nullptr); }

    std::vector<VkPhysicalDevice> adapters() const
    {
        std::uint32_t count=0;
        VK_OK(vkEnumeratePhysicalDevices(handle,&count,nullptr));
        std::vector<VkPhysicalDevice> devices(count);
        VK_OK(vkEnumeratePhysicalDevices(handle,&count,devices.data()));
        devices.resize(count);
        return devices;
    }
};

// Scope the real resources to the stand-alone fixture, including failures.
struct Fixture
{
    VkDevice device{};
    VkPhysicalDevice gpu{};
    VkQueue queue{};
    VkCommandPool pool{};
    VkImage image{};
    VkImageView all{}, middle{};
    VkBuffer buffer{};
    VkDeviceMemory depth{}, host{};
    VkFence fence{};

    ~Fixture()
    {
        if (device)
        {
            vkDeviceWaitIdle(device);
            vkDestroyFence(device,fence,nullptr);
            vkDestroyCommandPool(device,pool,nullptr);
            vkDestroyImageView(device,all,nullptr);
            vkDestroyImageView(device,middle,nullptr);
            vkDestroyImage(device,image,nullptr);
            vkDestroyBuffer(device,buffer,nullptr);
            vkFreeMemory(device,depth,nullptr);
            vkFreeMemory(device,host,nullptr);
            vkDestroyDevice(device,nullptr);
        }
    }

    void allocate(VkDeviceMemory& memory, VkMemoryRequirements req, VkMemoryPropertyFlags flags)
    {
        VkPhysicalDeviceMemoryProperties props{};
        vkGetPhysicalDeviceMemoryProperties(gpu,&props);
        VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        info.allocationSize=req.size;
        for (std::uint32_t i=0; i<props.memoryTypeCount; ++i)
        {
            if ((req.memoryTypeBits&(1u<<i)) && (props.memoryTypes[i].propertyFlags&flags)==flags)
            {
                info.memoryTypeIndex=i;
                VK_OK(vkAllocateMemory(device,&info,nullptr,&memory));
                return;
            }
        }
        throw Unsupported("no compatible memory type for the fixture");
    }

    void init(VkPhysicalDevice candidate, const VkPhysicalDeviceProperties& props)
    {
        gpu=candidate;
        if (props.deviceType!=VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
            props.deviceType!=VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
            throw Unsupported("only integrated and discrete GPUs are tested");
        if (props.apiVersion<VK_API_VERSION_1_3) throw Unsupported("requires Vulkan 1.3");
        VkPhysicalDeviceVulkan13Features features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 caps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        caps.pNext=&features;
        vkGetPhysicalDeviceFeatures2(gpu,&caps);
        if (!features.synchronization2) throw Unsupported("synchronization2 unavailable");
        if (!features.dynamicRendering) throw Unsupported("dynamic rendering unavailable");
        VkImageFormatProperties limits{};
        const auto support=vkGetPhysicalDeviceImageFormatProperties(gpu,VK_FORMAT_D32_SFLOAT,
            VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,depthUsage,0,&limits);
        if (support==VK_ERROR_FORMAT_NOT_SUPPORTED)
            throw Unsupported("D32 attachment, transfer source and sampling combination unavailable");
        check(support==VK_SUCCESS,"vkGetPhysicalDeviceImageFormatProperties");
        if (limits.maxMipLevels<2 || limits.maxArrayLayers<layers || limits.maxExtent.width<width ||
            limits.maxExtent.height<width || !(limits.sampleCounts&VK_SAMPLE_COUNT_1_BIT))
            throw Unsupported("insufficient D32 image limits");
        std::uint32_t count=0, family=0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu,&count,nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu,&count,families.data());
        for (; family<count; ++family)
            if (families[family].queueFlags&VK_QUEUE_GRAPHICS_BIT) break;
        if (family==count) throw Unsupported("no graphics queue");
        VkPhysicalDeviceVulkan13Features enabled{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        enabled.synchronization2=enabled.dynamicRendering=VK_TRUE;
        const float priority=1.f;
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex=family;
        q.queueCount=1;
        q.pQueuePriorities=&priority;
        VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dc.pNext=&enabled;
        dc.queueCreateInfoCount=1;
        dc.pQueueCreateInfos=&q;
        VK_OK(vkCreateDevice(gpu,&dc,nullptr,&device));
        vkGetDeviceQueue(device,family,0,&queue);
        VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pc.queueFamilyIndex=family;
        VK_OK(vkCreateCommandPool(device,&pc,nullptr,&pool));
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VK_OK(vkCreateFence(device,&fc,nullptr,&fence));

        VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ic.imageType=VK_IMAGE_TYPE_2D;
        ic.format=VK_FORMAT_D32_SFLOAT;
        ic.extent={width,width,1};
        ic.arrayLayers=layers;
        ic.mipLevels=2;
        ic.samples=VK_SAMPLE_COUNT_1_BIT;
        ic.usage=depthUsage;
        VK_OK(vkCreateImage(device,&ic,nullptr,&image));
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device,image,&req);
        allocate(depth,req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VK_OK(vkBindImageMemory(device,image,depth,0));
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image=image;
        view.viewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        view.format=ic.format;
        view.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,layers};
        VK_OK(vkCreateImageView(device,&view,nullptr,&all));
        view.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,1,2};
        VK_OK(vkCreateImageView(device,&view,nullptr,&middle));
        VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bc.size=bytes*2;
        bc.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        VK_OK(vkCreateBuffer(device,&bc,nullptr,&buffer));
        vkGetBufferMemoryRequirements(device,buffer,&req);
        allocate(host,req,VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        VK_OK(vkBindBufferMemory(device,buffer,host,0));
    }

    VkCommandBuffer begin()
    {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool=pool;
        ai.commandBufferCount=1;
        VkCommandBuffer cmd{};
        VK_OK(vkAllocateCommandBuffers(device,&ai,&cmd));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        VK_OK(vkBeginCommandBuffer(cmd,&bi));
        return cmd;
    }

    void submit(VkCommandBuffer cmd,bool last)
    {
        VK_OK(vkEndCommandBuffer(cmd));
        VkCommandBufferSubmitInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
        command.commandBuffer=cmd;
        VkSubmitInfo2 submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
        submitInfo.commandBufferInfoCount=1;
        submitInfo.pCommandBufferInfos=&command;
        VK_OK(vkQueueSubmit2(queue,1,&submitInfo,last ? fence : VK_NULL_HANDLE));
    }
};

void inspect(vk::Bindings bindings)
{
    Planner planner;
    planner.image(1,layers,2);
    planner.buffer(2,2*bytes);
    const auto full=Range::image(1,0,4,0,2);
    const auto inner=Range::image(1,1,2,1,1);
    planner.import({full,1,Stage::depthTests,Access::depthWrite});
    const auto reads=vk::lower(planner.step(1,{{full,1,Stage::fragment,Access::sample},
                                               {inner,1,Stage::compute,Access::sample}}),bindings);
    check(reads.images.size()==1,"overlap duplicated an image transition");
    const auto& a=reads.images.front();
    check(a.srcStageMask==vk::stages(Stage::depthTests) &&
          a.srcAccessMask==VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT &&
          a.dstStageMask==(VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT) &&
          a.dstAccessMask==VK_ACCESS_2_SHADER_SAMPLED_READ_BIT &&
          a.oldLayout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL &&
          a.newLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,"depth sampling masks");
    const auto rewrite=vk::lower(planner.step(2,{{inner,2,Stage::depthTests,Access::depthWrite}}),bindings);
    check(rewrite.images.size()==1,"WAR and WAW repeated a layout change");
    const auto& b=rewrite.images.front();
    check(b.subresourceRange.baseArrayLayer==1 && b.subresourceRange.layerCount==2 &&
          b.subresourceRange.baseMipLevel==1 && b.subresourceRange.levelCount==1 &&
          b.srcStageMask==(a.dstStageMask|a.srcStageMask) && b.dstStageMask==a.srcStageMask &&
          b.oldLayout==a.newLayout && b.newLayout==a.oldLayout,"page rewrite");
    const auto span=Range::buffer(2,64,256);
    planner.step(2,{{span,1,Stage::compute,Access::storageWrite}});
    const auto args=vk::lower(planner.step(2,{{Range::buffer(2,96,16),1,Stage::indirect,Access::indirect}}),bindings);
    check(args.buffers.size()==1 && args.buffers[0].offset==96 && args.buffers[0].size==16 &&
          args.buffers[0].srcAccessMask==VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT &&
          args.buffers[0].dstAccessMask==VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT &&
          args.buffers[0].srcQueueFamilyIndex==VK_QUEUE_FAMILY_IGNORED,"indirect buffer");

    // Metadata-only checks for color and storage roles. The real D32 image
    // is never used with these formats in a command buffer.
    bindings.images.at(1).aspect=VK_IMAGE_ASPECT_COLOR_BIT;
    Planner color;
    color.image(1);
    const auto r=Range::image(1);
    color.step(1,{{r,1,Stage::transfer,Access::transferWrite}});
    auto storage=vk::lower(color.step(1,{{r,2,Stage::compute,Access::storageWrite}}),bindings);
    check(storage.images[0].oldLayout==VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
          storage.images[0].newLayout==VK_IMAGE_LAYOUT_GENERAL,"image upload");
    auto load=vk::lower(color.step(1,{{r,2,Stage::compute,Access::storageRead}}),bindings);
    check(load.images[0].oldLayout==VK_IMAGE_LAYOUT_GENERAL && load.images[0].newLayout==VK_IMAGE_LAYOUT_GENERAL &&
          load.images[0].dstAccessMask==VK_ACCESS_2_SHADER_STORAGE_READ_BIT,"same-layout storage hazard");
    auto attachment=vk::lower(color.step(2,{{r,3,Stage::colorOutput,Access::colorWrite}}),bindings);
    check(attachment.images.size()==1 && attachment.images[0].newLayout==VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
          attachment.images[0].dstAccessMask==VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,"color attachment");
    const auto sample=vk::lower(color.step(3,{{r,3,Stage::fragment,Access::sample}}),bindings);
    check(sample.images[0].oldLayout==VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
          sample.images[0].newLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,"color to sampled");
    const auto second=vk::lower(color.step(3,{{r,3,Stage::vertex,Access::sample}}),bindings);
    check(second.images[0].oldLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
          second.images[0].newLayout==second.images[0].oldLayout &&
          second.images[0].dstStageMask==VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,"retained sampled layout");
    const auto blend=vk::lower(color.step(4,{{r,4,Stage::colorOutput,Access::colorAccumulate}}),bindings);
    check(blend.images[0].dstAccessMask==(VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),"blending needs prior contents");
    auto invalid=bindings;
    invalid.images.at(1).layers=1;
    bool rejected=false;
    try { vk::lower(planner.step(3,{{inner,2,Stage::fragment,Access::sample}}),invalid); }
    catch (const std::invalid_argument&) { rejected=true; }
    check(rejected,"image range beyond physical binding accepted");
    std::cout << "PASS metadata for overlapping readers, mip rewrite, storage, indirect and color\n";
}

void clear(VkCommandBuffer cmd, VkImageView view, std::uint32_t count, float value)
{
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView=view;
    depth.imageLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil={value,0};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea.extent={width,width};
    rendering.layerCount=count;
    rendering.pDepthAttachment=&depth;
    vkCmdBeginRendering(cmd,&rendering);
    vkCmdEndRendering(cmd);
}

void execute(Fixture& f,const vk::Bindings& bindings)
{
    Planner planner;
    planner.image(1,layers,2);
    planner.buffer(2,bytes*2);
    const auto all=Range::image(1,0,layers);
    const auto middle=Range::image(1,1,2);
    VkCommandBuffer cmd=f.begin();
    auto barrier=[&](std::uint64_t submission,std::initializer_list<Use> uses) {
        vk::lower(planner.step(submission,uses),bindings).record(cmd);
    };
    auto copy=[&]() {
        VkBufferImageCopy region{};
        region.imageSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,0,0,layers};
        region.imageExtent={width,width,1};
        vkCmdCopyImageToBuffer(cmd,f.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,f.buffer,1,&region);
    };
    barrier(1,{{all,1,Stage::depthTests,Access::depthWrite}});
    clear(cmd,f.all,layers,.25f);
    barrier(1,{{all,1,Stage::transfer,Access::transferRead},
               {Range::buffer(2,0,bytes),1,Stage::transfer,Access::transferWrite}});
    copy();
    f.submit(cmd,false);
    cmd=f.begin();
    // Archive the original pixels in a disjoint range, then overwrite the
    // source. This exercises transfer RAW, WAR and WAW on the actual queue.
    barrier(2,{{Range::buffer(2,0,bytes),1,Stage::transfer,Access::transferRead},
               {Range::buffer(2,bytes,bytes),1,Stage::transfer,Access::transferWrite}});
    const VkBufferCopy archive{0,bytes,bytes};
    vkCmdCopyBuffer(cmd,f.buffer,f.buffer,1,&archive);
    barrier(2,{{middle,2,Stage::depthTests,Access::depthWrite}});
    clear(cmd,f.middle,2,.75f);
    barrier(2,{{Range::image(1,0),1,Stage::transfer,Access::transferRead},
               {middle,2,Stage::transfer,Access::transferRead},
               {Range::image(1,3),1,Stage::transfer,Access::transferRead},
               {Range::buffer(2,0,bytes),2,Stage::transfer,Access::transferWrite}});
    copy();
    // CPU ownership needs both a host dependency and completion.
    VkMemoryBarrier2 host{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    host.srcStageMask=VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    host.srcAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;
    host.dstStageMask=VK_PIPELINE_STAGE_2_HOST_BIT;
    host.dstAccessMask=VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.memoryBarrierCount=1;
    info.pMemoryBarriers=&host;
    vkCmdPipelineBarrier2(cmd,&info);
    f.submit(cmd,true);
    VK_OK(vkWaitForFences(f.device,1,&f.fence,VK_TRUE,10'000'000'000ull));
    void* ptr=nullptr;
    VK_OK(vkMapMemory(f.device,f.host,0,bytes*2,0,&ptr));
    const auto* values=static_cast<const float*>(ptr);
    unsigned errors=0;
    for (unsigned i=0; i<pixels; ++i)
    {
        const auto layer=i/(width*width);
        errors+=values[i+pixels]!=.25f;
        errors+=values[i]!=(layer==1 || layer==2 ? .75f : .25f);
    }
    vkUnmapMemory(f.device,f.host);
    check(!errors,"depth readback mismatch");
    std::cout << "PASS two queue submissions, four D32 layers, " << 2*pixels
              << " exact depth values including two rewritten layers and transfer buffer reuse\n";
}
} // namespace

int main() try
{
    Instance instance;
    unsigned passed=0, skipped=0, failed=0;
    for (auto gpu : instance.adapters())
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu,&props);
        std::cout << "Vulkan 1.3 synchronization2 on " << props.deviceName << '\n';
        try
        {
            Fixture fixture;
            fixture.init(gpu,props);
            vk::Bindings bindings;
            bindings.images.emplace(1,vk::Image{fixture.image,VK_IMAGE_ASPECT_DEPTH_BIT,layers,2});
            bindings.buffers.emplace(2,vk::Buffer{fixture.buffer,bytes*2});
            inspect(bindings);
            execute(fixture,bindings);
            std::cout << "PASS " << props.deviceName << '\n';
            ++passed;
        }
        catch (const Unsupported& e)
        {
            std::cout << "SKIP " << props.deviceName << " - " << e.what() << '\n';
            ++skipped;
        }
        catch (const std::exception& e)
        {
            std::cerr << "FAIL " << props.deviceName << " - " << e.what() << '\n';
            ++failed;
        }
    }
    std::cout << "Adapters passed " << passed << ", skipped " << skipped << ", failed " << failed << '\n';
    check(passed || failed,"no compatible discrete or integrated GPU");
    return failed ? 1 : 0;
}
catch (const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
