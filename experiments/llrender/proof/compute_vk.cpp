// SPDX-License-Identifier: GPL-3.0-or-later
// Independent consumer of the same mesh and Slang compute entry. No surface.
#include <vulkan/vulkan.h>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
#define VK_OK(call) check((call)==VK_SUCCESS, #call)

static std::vector<uint32_t> read(const char* name) {
    std::ifstream in(name,std::ios::ate | std::ios::binary);
    check(bool(in),name);
    auto bytes = static_cast<size_t>(in.tellg());
    check(bytes != 0 && bytes % 4 == 0 && bytes < 1024*1024,"data size");
    std::vector<uint32_t> data(bytes/4);
    in.seekg(0);
    check(bool(in.read(reinterpret_cast<char*>(data.data()),bytes)),name);
    return data;
}

int main() try {
    auto spirv = read("prepare.spv");
    auto mesh = read("vertices.bin");
    auto reference = read("commands.bin");
    check(mesh.size()==48*4 && reference.size()==360*5, "shape");
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion=VK_API_VERSION_1_2;
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo=&app;
    VkInstance instance{};
    VK_OK(vkCreateInstance(&ci,nullptr,&instance));
    uint32_t count=0;
    VK_OK(vkEnumeratePhysicalDevices(instance,&count,nullptr));
    std::vector<VkPhysicalDevice> devices(count);
    VK_OK(vkEnumeratePhysicalDevices(instance,&count,devices.data()));
    VkPhysicalDevice gpu{};
    VkPhysicalDeviceProperties props{};
    uint32_t family=0;
    for (auto candidate : devices) {
        VkPhysicalDeviceProperties p{};
        vkGetPhysicalDeviceProperties(candidate,&p);
        if (p.apiVersion < VK_API_VERSION_1_2) continue;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate,&count,nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate,&count,families.data());
        for(uint32_t j=0;j<count;++j) {
            if (!(families[j].queueFlags & VK_QUEUE_COMPUTE_BIT)) continue;
            gpu=candidate;
            family=j;
            props=p;
            break;
        }
        if(gpu && props.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) break;
    }
    check(gpu!=VK_NULL_HANDLE,"Vulkan 1.2 compute device");
    std::cout << props.deviceName << '\n';
    float priority=1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex=family;
    qci.queueCount=1;
    qci.pQueuePriorities=&priority;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount=1;
    di.pQueueCreateInfos=&qci;
    VkDevice dev{};
    VK_OK(vkCreateDevice(gpu,&di,nullptr,&dev));
    VkQueue queue{};
    vkGetDeviceQueue(dev,family,0,&queue);

    VkPhysicalDeviceMemoryProperties mem{};
    vkGetPhysicalDeviceMemoryProperties(gpu,&mem);
    std::array<VkBuffer,2> buffers{};
    std::array<VkDeviceMemory,2> memory{};
    std::array<VkDescriptorSetLayoutBinding,2> bindings{};
    std::array<VkDescriptorBufferInfo,2> info{};
    const VkDeviceSize sizes[]={mesh.size()*4,reference.size()*4};
    for(uint32_t i=0;i<2;++i) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size=sizes[i];
        bi.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        VK_OK(vkCreateBuffer(dev,&bi,nullptr,&buffers[i]));
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(dev,buffers[i],&req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize=req.size;
        constexpr auto flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (;ai.memoryTypeIndex<mem.memoryTypeCount;++ai.memoryTypeIndex)
            if ((req.memoryTypeBits & (1u<<ai.memoryTypeIndex)) &&
                (mem.memoryTypes[ai.memoryTypeIndex].propertyFlags & flags)==flags) break;
        check(ai.memoryTypeIndex<mem.memoryTypeCount,"coherent memory for fixture");
        VK_OK(vkAllocateMemory(dev,&ai,nullptr,&memory[i]));
        VK_OK(vkBindBufferMemory(dev,buffers[i],memory[i],0));
        bindings[i]={i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        info[i]={buffers[i],0,sizes[i]};
        void* mapped=nullptr;
        VK_OK(vkMapMemory(dev,memory[i],0,sizes[i],0,&mapped));
        if(i==0) std::memcpy(mapped,mesh.data(),sizes[i]);
        else std::memset(mapped,0xff,sizes[i]);
        vkUnmapMemory(dev,memory[i]);
    }

    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount=2;
    li.pBindings=bindings.data();
    VkDescriptorSetLayout layout{};
    VK_OK(vkCreateDescriptorSetLayout(dev,&li,nullptr,&layout));
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,2};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets=1;
    pi.poolSizeCount=1;
    pi.pPoolSizes=&ps;
    VkDescriptorPool pool{};
    VK_OK(vkCreateDescriptorPool(dev,&pi,nullptr,&pool));
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool=pool;
    alloc.descriptorSetCount=1;
    alloc.pSetLayouts=&layout;
    VkDescriptorSet set{};
    VK_OK(vkAllocateDescriptorSets(dev,&alloc,&set));
    for (uint32_t i=0;i<2;++i) {
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet=set;
        w.dstBinding=i;
        w.descriptorCount=1;
        w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo=&info[i];
        vkUpdateDescriptorSets(dev,1,&w,0,nullptr);
    }
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount=1;
    pli.pSetLayouts=&layout;
    VkPipelineLayout pipelineLayout{};
    VK_OK(vkCreatePipelineLayout(dev,&pli,nullptr,&pipelineLayout));
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    si.codeSize=spirv.size()*4;
    si.pCode=spirv.data();
    VkShaderModule module{};
    VK_OK(vkCreateShaderModule(dev,&si,nullptr,&module));
    VkComputePipelineCreateInfo pc{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pc.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pc.stage.module=module;
    pc.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;
    pc.stage.pName="main";
    pc.layout=pipelineLayout;
    VkPipeline pipeline{};
    VK_OK(vkCreateComputePipelines(dev,VK_NULL_HANDLE,1,&pc,nullptr,&pipeline));
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.queueFamilyIndex=family;
    VkCommandPool commandPool{};
    VK_OK(vkCreateCommandPool(dev,&cp,nullptr,&commandPool));
    VkCommandBufferAllocateInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cb.commandPool=commandPool;
    cb.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cb.commandBufferCount=1;
    VkCommandBuffer cmd{};
    VK_OK(vkAllocateCommandBuffers(dev,&cb,&cmd));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK_OK(vkBeginCommandBuffer(cmd,&begin));
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipelineLayout,0,1,&set,0,nullptr);
    vkCmdDispatch(cmd,(360+31)/32,1,1);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                         0,1,&barrier,0,nullptr,0,nullptr);
    VK_OK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount=1;
    submit.pCommandBuffers=&cmd;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence{};
    VK_OK(vkCreateFence(dev,&fi,nullptr,&fence));
    VK_OK(vkQueueSubmit(queue,1,&submit,fence));
    VK_OK(vkWaitForFences(dev,1,&fence,VK_TRUE,10'000'000'000ULL));
    void* output=nullptr;
    VK_OK(vkMapMemory(dev,memory[1],0,sizes[1],0,&output));
    const bool match=std::memcmp(output,reference.data(),sizes[1])==0;
    vkUnmapMemory(dev,memory[1]);
    vkDestroyFence(dev,fence,nullptr);
    vkDestroyCommandPool(dev,commandPool,nullptr);
    vkDestroyPipeline(dev,pipeline,nullptr);
    vkDestroyShaderModule(dev,module,nullptr);
    vkDestroyPipelineLayout(dev,pipelineLayout,nullptr);
    vkDestroyDescriptorPool(dev,pool,nullptr);
    vkDestroyDescriptorSetLayout(dev,layout,nullptr);
    for (uint32_t i=0;i<2;++i) {
        vkDestroyBuffer(dev,buffers[i],nullptr);
        vkFreeMemory(dev,memory[i],nullptr);
    }
    vkDestroyDevice(dev,nullptr);
    vkDestroyInstance(instance,nullptr);
    check(match,"GL and Vulkan indirect buffers differ");
    std::cout << sizes[1] << '\n';
    return 0;
} catch(const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
