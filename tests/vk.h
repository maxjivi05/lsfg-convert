// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vulkan/vulkan.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace vk {

inline void ok(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string("Vulkan: ") + what + " " + std::to_string(r));
}

inline std::vector<uint8_t> load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot read " + path);
    return {std::istreambuf_iterator<char>(f), {}};
}

struct Memory {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* at = nullptr;
    VkDeviceSize size = 0;
};

struct Picture {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t w = 0, h = 0, layers = 1;
};

inline uint32_t texel(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8_UNORM: return 1;
    case VK_FORMAT_R16_SFLOAT: case VK_FORMAT_R16_UNORM: return 2;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 8;
    default: return 4;
    }
}

class Gpu {
public:
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    float period = 1.0f;
    std::string name;

    Gpu() {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "test", 0, nullptr, 0, VK_API_VERSION_1_3};
        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 0, nullptr};
        ok(vkCreateInstance(&ici, nullptr, &instance), "instance");
        uint32_t n = 0;
        vkEnumeratePhysicalDevices(instance, &n, nullptr);
        std::vector<VkPhysicalDevice> all(n);
        vkEnumeratePhysicalDevices(instance, &n, all.data());
        const char* want = std::getenv("TEST_GPU");
        for (VkPhysicalDevice p : all) {
            VkPhysicalDeviceProperties q;
            vkGetPhysicalDeviceProperties(p, &q);
            if (std::strstr(q.deviceName, want ? want : "llvmpipe")) physical = p, name = q.deviceName, period = q.limits.timestampPeriod;
        }
        if (!physical) throw std::runtime_error("no such device");
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &priority};
        VkPhysicalDeviceVulkan12Features f12{};
        f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        f12.shaderFloat16 = VK_TRUE;
        VkPhysicalDeviceRobustness2FeaturesEXT robust{};
        robust.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT;
        robust.nullDescriptor = VK_TRUE;
        robust.pNext = &f12;
        VkPhysicalDeviceFeatures2 f{};
        f.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f.pNext = &robust;
        f.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
        f.features.shaderStorageImageExtendedFormats = VK_TRUE;
        f.features.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
        f.features.shaderStorageImageArrayDynamicIndexing = VK_TRUE;
        f.features.shaderImageGatherExtended = VK_TRUE;
        const char* ext[] = {VK_EXT_ROBUSTNESS_2_EXTENSION_NAME};
        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f, 0, 1, &qci, 0, nullptr, 1, ext, nullptr};
        ok(vkCreateDevice(physical, &dci, nullptr, &device), "device");
        vkGetDeviceQueue(device, 0, 0, &queue);
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
        ok(vkCreateCommandPool(device, &pci, nullptr, &pool), "pool");
        VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        ok(vkAllocateCommandBuffers(device, &cai, &cmd), "commands");
    }

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags want) const {
        VkPhysicalDeviceMemoryProperties p;
        vkGetPhysicalDeviceMemoryProperties(physical, &p);
        for (uint32_t i = 0; i < p.memoryTypeCount; i++)
            if ((bits >> i & 1) && (p.memoryTypes[i].propertyFlags & want) == want) return i;
        throw std::runtime_error("no memory type");
    }

    Memory buffer(VkDeviceSize size) const {
        Memory m;
        m.size = size;
        VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, size,
                              VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
        ok(vkCreateBuffer(device, &ci, nullptr, &m.buffer), "buffer");
        VkMemoryRequirements r;
        vkGetBufferMemoryRequirements(device, m.buffer, &r);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size,
                                memoryType(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        ok(vkAllocateMemory(device, &ai, nullptr, &m.memory), "memory");
        vkBindBufferMemory(device, m.buffer, m.memory, 0);
        ok(vkMapMemory(device, m.memory, 0, VK_WHOLE_SIZE, 0, &m.at), "map");
        return m;
    }

    Picture picture(uint32_t w, uint32_t h, VkFormat format, uint32_t layers = 1, bool arrayed = false) const {
        Picture p;
        p.w = w, p.h = h, p.format = format, p.layers = layers;
        VkImageCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ci.imageType = VK_IMAGE_TYPE_2D, ci.format = format, ci.extent = {w, h, 1};
        ci.mipLevels = 1, ci.arrayLayers = layers, ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ok(vkCreateImage(device, &ci, nullptr, &p.image), "image");
        VkMemoryRequirements r;
        vkGetImageMemoryRequirements(device, p.image, &r);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, memoryType(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        ok(vkAllocateMemory(device, &ai, nullptr, &p.memory), "image memory");
        vkBindImageMemory(device, p.image, p.memory, 0);
        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = p.image, vi.viewType = arrayed ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, vi.format = format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
        ok(vkCreateImageView(device, &vi, nullptr, &p.view), "view");
        return p;
    }

    void begin() const {
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
        ok(vkBeginCommandBuffer(cmd, &bi), "begin");
    }

    void end() const {
        ok(vkEndCommandBuffer(cmd), "end");
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &cmd, 0, nullptr};
        ok(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "submit");
        ok(vkQueueWaitIdle(queue), "wait");
    }

    void barrier() const {
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
    }

    void clear(const Picture& p) const {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                               VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, p.image,
                               {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, p.layers}};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        const VkClearColorValue zero{};
        const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, p.layers};
        vkCmdClearColorImage(cmd, p.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
    }

    void copy(const Memory& m, const Picture& p, bool out) const {
        const VkBufferImageCopy c{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, p.layers}, {0, 0, 0}, {p.w, p.h, 1}};
        if (out) vkCmdCopyImageToBuffer(cmd, p.image, VK_IMAGE_LAYOUT_GENERAL, m.buffer, 1, &c);
        else vkCmdCopyBufferToImage(cmd, m.buffer, p.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    }

    VkSampler sampler(VkSamplerAddressMode mode, bool white = false) const {
        VkSamplerCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        ci.magFilter = ci.minFilter = VK_FILTER_LINEAR;
        ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        ci.addressModeU = ci.addressModeV = ci.addressModeW = mode;
        ci.maxLod = VK_LOD_CLAMP_NONE;
        ci.borderColor = white ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
        VkSampler s;
        ok(vkCreateSampler(device, &ci, nullptr, &s), "sampler");
        return s;
    }

    struct Program {
        VkDescriptorSetLayout set = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
    };

    Program program(const std::vector<uint8_t>& spirv, const std::vector<VkDescriptorSetLayoutBinding>& bindings, uint32_t push = 0) const {
        Program p;
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, static_cast<uint32_t>(bindings.size()), bindings.data()};
        ok(vkCreateDescriptorSetLayout(device, &li, nullptr, &p.set), "set layout");
        const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, push};
        VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &p.set, push ? 1u : 0u, &range};
        ok(vkCreatePipelineLayout(device, &pi, nullptr, &p.layout), "pipeline layout");
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, spirv.size(), reinterpret_cast<const uint32_t*>(spirv.data())};
        VkShaderModule module;
        ok(vkCreateShaderModule(device, &mi, nullptr, &module), "module");
        VkComputePipelineCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr};
        ci.layout = p.layout;
        ok(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &p.pipeline), "pipeline");
        vkDestroyShaderModule(device, module, nullptr);
        return p;
    }

    VkDescriptorPool sets(uint32_t count) const {
        const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count * 16},
                                              {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, count * 12}, {VK_DESCRIPTOR_TYPE_SAMPLER, count * 3},
                                              {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, count * 64}};
        VkDescriptorPoolCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, count, 5, sizes};
        VkDescriptorPool p;
        ok(vkCreateDescriptorPool(device, &ci, nullptr, &p), "descriptor pool");
        return p;
    }

    VkDescriptorSet set(VkDescriptorPool from, VkDescriptorSetLayout layout) const {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, from, 1, &layout};
        VkDescriptorSet s;
        ok(vkAllocateDescriptorSets(device, &ai, &s), "descriptor set");
        return s;
    }
};

}
