// SPDX-License-Identifier: GPL-3.0-or-later
// Windowless Vulkan 1.3 runner for deferred_test.py's non-resident records.
// The GPU index is explicit. There is no swapchain or fallback to another driver.
#include "../vk/synchronization.h"
#include <array>
#include <charconv>
#include <fstream>
#include <iostream>
#include <string_view>

namespace
{
using namespace render::sync;
namespace vk = render::vk;
using U = std::uint32_t;
constexpr U maps = 7, constants = 46*16;
constexpr VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT;

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}
void checked(VkResult result, const char* operation)
{
    if (result!=VK_SUCCESS)
        throw std::runtime_error(std::string(operation)+" failed with VkResult "+std::to_string(result));
}
#define VK_OK(expr) checked((expr),#expr)

struct Image
{
    VkImage handle{};
    VkDeviceMemory memory{};
    VkImageView view{};
};

struct Run
{
    VkInstance instance{};
    VkPhysicalDevice gpu{};
    VkDevice device{};
    VkQueue queue{};
    VkCommandPool commands{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkDescriptorSetLayout schema{};
    VkDescriptorPool descriptors{};
    VkDescriptorSet set{};
    VkSampler nearest{}, linear{};
    VkPipelineLayout layout{};
    VkShaderModule vert{}, frag{};
    VkPipeline pipeline{};
    VkBuffer staging{};
    VkDeviceMemory host{};
    void* mapped{};
    std::array<Image,maps+1> images{};
    VkExtent2D extent{};
    U imageBytes{};
    Planner planner;
    vk::Bindings bindings;

    ~Run()
    {
        if (device)
        {
            vkDeviceWaitIdle(device);
            vkDestroyCommandPool(device,commands,nullptr);
            vkDestroyFence(device,fence,nullptr);
            vkDestroyPipeline(device,pipeline,nullptr);
            vkDestroyPipelineLayout(device,layout,nullptr);
            vkDestroyShaderModule(device,vert,nullptr);
            vkDestroyShaderModule(device,frag,nullptr);
            vkDestroyDescriptorPool(device,descriptors,nullptr);
            vkDestroyDescriptorSetLayout(device,schema,nullptr);
            vkDestroySampler(device,nearest,nullptr);
            vkDestroySampler(device,linear,nullptr);
            for (auto& i : images)
            {
                vkDestroyImageView(device,i.view,nullptr);
                vkDestroyImage(device,i.handle,nullptr);
                vkFreeMemory(device,i.memory,nullptr);
            }
            if (mapped) vkUnmapMemory(device,host);
            vkDestroyBuffer(device,staging,nullptr);
            vkFreeMemory(device,host,nullptr);
            vkDestroyDevice(device,nullptr);
        }
        vkDestroyInstance(instance,nullptr);
    }

    std::vector<VkPhysicalDevice> adapters()
    {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion=VK_API_VERSION_1_3;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo=&app;
        VK_OK(vkCreateInstance(&ci,nullptr,&instance));
        U count=0;
        VK_OK(vkEnumeratePhysicalDevices(instance,&count,nullptr));
        require(count!=0,"no Vulkan adapters");
        std::vector<VkPhysicalDevice> list(count);
        VK_OK(vkEnumeratePhysicalDevices(instance,&count,list.data()));
        list.resize(count);
        return list;
    }

    void open(VkPhysicalDevice selected)
    {
        gpu=selected;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu,&props);
        require(props.apiVersion>=VK_API_VERSION_1_3,"Vulkan 1.3 required");
        VkFormatProperties support{};
        vkGetPhysicalDeviceFormatProperties(gpu,format,&support);
        const auto needed=VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
            VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        require((support.optimalTilingFeatures&needed)==needed,"requires filterable RGBA32F attachments");
        U count=0,family=0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu,&count,nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu,&count,families.data());
        while (family<count && !(families[family].queueFlags&VK_QUEUE_GRAPHICS_BIT)) ++family;
        require(family<count,"no graphics queue");
        const float priority=1;
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex=family;
        q.queueCount=1;
        q.pQueuePriorities=&priority;
        VkPhysicalDeviceVulkan13Features modern{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        modern.dynamicRendering=modern.synchronization2=VK_TRUE;
        VkPhysicalDeviceVulkan11Features draws{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
        draws.shaderDrawParameters=VK_TRUE; // Slang emits BaseVertex even for the fullscreen triangle.
        draws.pNext=&modern;
        VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dc.pNext=&draws;
        dc.queueCreateInfoCount=1;
        dc.pQueueCreateInfos=&q;
        VK_OK(vkCreateDevice(gpu,&dc,nullptr,&device));
        vkGetDeviceQueue(device,family,0,&queue);
        VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pc.queueFamilyIndex=family;
        VK_OK(vkCreateCommandPool(device,&pc,nullptr,&commands));
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool=commands;
        ai.commandBufferCount=1;
        VK_OK(vkAllocateCommandBuffers(device,&ai,&cmd));
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VK_OK(vkCreateFence(device,&fc,nullptr,&fence));
    }

    void allocate(VkDeviceMemory& memory, VkMemoryRequirements req, VkMemoryPropertyFlags flags)
    {
        VkPhysicalDeviceMemoryProperties types{};
        vkGetPhysicalDeviceMemoryProperties(gpu,&types);
        for (U i=0;i<types.memoryTypeCount;++i)
        {
            if (!(req.memoryTypeBits&(1u<<i)) || (types.memoryTypes[i].propertyFlags&flags)!=flags) continue;
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            ai.memoryTypeIndex=i;
            ai.allocationSize=req.size;
            VK_OK(vkAllocateMemory(device,&ai,nullptr,&memory));
            return;
        }
        throw std::runtime_error("no suitable Vulkan memory type");
    }

    void storage()
    {
        // Each fixture gets one bounded staging allocation. A frame fence
        // protects its reuse. The input and result ranges never overlap.
        VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        b.size=constants+(maps+1)*imageBytes;
        b.usage=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VK_OK(vkCreateBuffer(device,&b,nullptr,&staging));
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device,staging,&req);
        allocate(host,req,VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        VK_OK(vkBindBufferMemory(device,staging,host,0));
        VK_OK(vkMapMemory(device,host,0,b.size,0,&mapped));
        for (U i=0;i<=maps;++i)
        {
            auto& target=images[i];
            VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ci.imageType=VK_IMAGE_TYPE_2D;
            ci.format=format;
            ci.extent={extent.width,extent.height,1};
            ci.arrayLayers=ci.mipLevels=1;
            ci.samples=VK_SAMPLE_COUNT_1_BIT;
            ci.usage=i<maps ? VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT :
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            VK_OK(vkCreateImage(device,&ci,nullptr,&target.handle));
            vkGetImageMemoryRequirements(device,target.handle,&req);
            allocate(target.memory,req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            VK_OK(vkBindImageMemory(device,target.handle,target.memory,0));
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image=target.handle;
            view.viewType=VK_IMAGE_VIEW_TYPE_2D;
            view.format=format;
            view.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            VK_OK(vkCreateImageView(device,&view,nullptr,&target.view));
            planner.image(i+1);
            bindings.images.emplace(i+1,vk::Image{target.handle,VK_IMAGE_ASPECT_COLOR_BIT,1,1});
        }
    }

    void descriptorsForPass()
    {
        VkSamplerCreateInfo s{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        s.addressModeU=s.addressModeV=s.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VK_OK(vkCreateSampler(device,&s,nullptr,&nearest));
        s.minFilter=s.magFilter=VK_FILTER_LINEAR;
        VK_OK(vkCreateSampler(device,&s,nullptr,&linear));
        constexpr auto sampler=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, block=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        std::array<VkDescriptorSetLayoutBinding,maps+1> entries{};
        for (U i=0;i<=maps;++i)
            entries[i]={i,i<maps ? sampler : block,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        VkDescriptorSetLayoutCreateInfo sc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sc.bindingCount=maps+1;
        sc.pBindings=entries.data();
        VK_OK(vkCreateDescriptorSetLayout(device,&sc,nullptr,&schema));
        const VkDescriptorPoolSize sizes[]={{sampler,maps},{block,1}};
        VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pc.maxSets=1;
        pc.poolSizeCount=2;
        pc.pPoolSizes=sizes;
        VK_OK(vkCreateDescriptorPool(device,&pc,nullptr,&descriptors));
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool=descriptors;
        alloc.descriptorSetCount=1;
        alloc.pSetLayouts=&schema;
        VK_OK(vkAllocateDescriptorSets(device,&alloc,&set));
        VkDescriptorBufferInfo ubo{staging,0,constants};
        for (U i=0;i<=maps;++i)
        {
            VkDescriptorImageInfo image{i==5 ? linear : nearest,images[i].view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet=set;
            write.dstBinding=i;
            write.descriptorCount=1;
            write.descriptorType=entries[i].descriptorType;
            if (i<maps) write.pImageInfo=&image;
            else write.pBufferInfo=&ubo;
            vkUpdateDescriptorSets(device,1,&write,0,nullptr);
        }
    }

    void shader(const char* path, VkShaderModule& module)
    {
        std::ifstream file(path,std::ios::binary|std::ios::ate);
        file.exceptions(std::ios::failbit|std::ios::badbit);
        const std::streamoff bytes=file.tellg();
        require(bytes>0 && bytes<=16*1024*1024 && bytes%4==0,"bad SPIR-V size");
        std::vector<U> words(static_cast<std::size_t>(bytes/4));
        file.seekg(0);
        file.read(reinterpret_cast<char*>(words.data()),bytes);
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize=words.size()*4;
        ci.pCode=words.data();
        VK_OK(vkCreateShaderModule(device,&ci,nullptr,&module));
    }

    void pipelineForPass()
    {
        shader("vert.spv",vert);
        shader("frag.spv",frag);
        VkPipelineLayoutCreateInfo lc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        lc.setLayoutCount=1;
        lc.pSetLayouts=&schema;
        VK_OK(vkCreatePipelineLayout(device,&lc,nullptr,&layout));
        const VkPipelineShaderStageCreateInfo stages[]={
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_VERTEX_BIT,vert,"main",nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_FRAGMENT_BIT,frag,"main",nullptr}};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        // Increasing framebuffer Y matches the GL fixture's increasing readback row.
        VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};
        VkRect2D rect{{0,0},extent};
        VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vs.viewportCount=vs.scissorCount=1;
        vs.pViewports=&viewport;
        vs.pScissors=&rect;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.lineWidth=1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState rgba{};
        rgba.colorWriteMask=0xf;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount=1;
        blend.pAttachments=&rgba;
        VkPipelineRenderingCreateInfo render{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        render.colorAttachmentCount=1;
        render.pColorAttachmentFormats=&format;
        VkGraphicsPipelineCreateInfo pc{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pc.pNext=&render;
        pc.stageCount=2;
        pc.pStages=stages;
        pc.pVertexInputState=&vi;
        pc.pInputAssemblyState=&ia;
        pc.pViewportState=&vs;
        pc.pRasterizationState=&raster;
        pc.pMultisampleState=&ms;
        pc.pColorBlendState=&blend;
        pc.layout=layout;
        VK_OK(vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&pc,nullptr,&pipeline));
    }

    void draw(U serial)
    {
        VK_OK(vkResetCommandPool(device,commands,0));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK_OK(vkBeginCommandBuffer(cmd,&begin));
        std::array<Use,maps> uploads{};
        std::array<Use,maps+1> pass{};
        for (U i=0;i<maps;++i)
        {
            uploads[i]={Range::image(i+1),serial,Stage::transfer,Access::transferWrite};
            pass[i]={Range::image(i+1),serial,Stage::fragment,Access::sample};
        }
        pass[maps]={Range::image(maps+1),serial,Stage::colorOutput,Access::colorWrite};
        vk::lower(planner.step(serial,uploads),bindings).record(cmd);
        VkBufferImageCopy copy{};
        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.imageExtent={extent.width,extent.height,1};
        copy.bufferOffset=constants;
        for (U i=0;i<maps;++i)
        {
            vkCmdCopyBufferToImage(cmd,staging,images[i].handle,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
            copy.bufferOffset+=imageBytes;
        }
        vk::lower(planner.step(serial,pass),bindings).record(cmd);
        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView=images[maps].view;
        color.imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        color.clearValue.color={{-1.f,-1.f,-1.f,-1.f}};
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea.extent=extent;
        rendering.layerCount=rendering.colorAttachmentCount=1;
        rendering.pColorAttachments=&color;
        vkCmdBeginRendering(cmd,&rendering);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&set,0,nullptr);
        vkCmdDraw(cmd,3,1,0,0);
        vkCmdEndRendering(cmd);
        vk::lower(planner.step(serial,{{Range::image(maps+1),serial,Stage::transfer,Access::transferRead}}),
                  bindings).record(cmd);
        vkCmdCopyImageToBuffer(cmd,images[maps].handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,staging,1,&copy);
        VkMemoryBarrier2 visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        visible.srcStageMask=VK_PIPELINE_STAGE_2_COPY_BIT;
        visible.srcAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;
        visible.dstStageMask=VK_PIPELINE_STAGE_2_HOST_BIT;
        visible.dstAccessMask=VK_ACCESS_2_HOST_READ_BIT;
        VkDependencyInfo finish{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        finish.memoryBarrierCount=1;
        finish.pMemoryBarriers=&visible;
        vkCmdPipelineBarrier2(cmd,&finish);
        VK_OK(vkEndCommandBuffer(cmd));
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount=1;
        submit.pCommandBuffers=&cmd;
        VK_OK(vkQueueSubmit(queue,1,&submit,fence));
        VK_OK(vkWaitForFences(device,1,&fence,VK_TRUE,10'000'000'000ULL));
        VK_OK(vkResetFences(device,1,&fence));
    }

    void replay()
    {
        std::ifstream input("lights.bin",std::ios::binary);
        input.exceptions(std::ios::failbit|std::ios::badbit);
        U header[3];
        input.read(reinterpret_cast<char*>(header),sizeof header);
        const auto [width,height,count]=header;
        require(width && width<=256 && height && height<=256 && count && count<=2048,"invalid pass extent");
        extent={width,height};
        imageBytes=width*height*16;
        storage();
        descriptorsForPass();
        pipelineForPass();
        std::ofstream output("linear.bin",std::ios::binary);
        output.exceptions(std::ios::failbit|std::ios::badbit);
        auto data=static_cast<char*>(mapped);
        const U bytes=constants+maps*imageBytes;
        for (U serial=1;serial<=count;++serial)
        {
            input.read(data,bytes);
            draw(serial);
            output.write(data+bytes,imageBytes);
        }
        require(input.peek()==std::char_traits<char>::eof(),"trailing fixture data");
        output.close();
    }
};

std::string field(std::string text)
{
    for (char& c : text) if (c=='\t' || c=='\r' || c=='\n') c=' ';
    return text;
}

void identify(U index,VkPhysicalDevice gpu)
{
    VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 details{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    auto& p=details.properties;
    vkGetPhysicalDeviceProperties(gpu,&p);
    if (p.apiVersion>=VK_API_VERSION_1_2)
    {
        details.pNext=&driver;
        vkGetPhysicalDeviceProperties2(gpu,&details);
    }
    std::cout << index << '\t' << p.vendorID << '\t' << p.deviceID << '\t' << p.deviceType << '\t'
              << field(p.deviceName) << '\t' << field(driver.driverInfo) << '\n';
}
} // namespace

int main(int argc, char** argv) try
{
    require(argc==2,"usage: headless list | headless <adapter index>");
    Run run;
    const auto devices=run.adapters();
    std::string_view arg(argv[1]);
    if (arg=="list")
    {
        for (U i=0;i<devices.size();++i) identify(i,devices[i]);
        return 0;
    }
    U index=0;
    auto parsed=std::from_chars(arg.data(),arg.data()+arg.size(),index);
    require(parsed.ec==std::errc{} && parsed.ptr==arg.data()+arg.size() && index<devices.size(),"unknown adapter");
    run.open(devices[index]);
    run.replay();
    identify(index,run.gpu);
    return 0;
}
catch (const std::exception& e)
{
    std::cerr << "headless: " << e.what() << '\n';
    return 1;
}
