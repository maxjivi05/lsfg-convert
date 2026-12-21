// SPDX-License-Identifier: GPL-3.0-or-later
#include "vk.h"

#include "lsfg_chain.hpp"
#include "lsfg_dll.h"
#include "lsfg_dxbc.h"
#include "lsfg_shaders.hpp"

LsfgVkDispatch vkd;

namespace lsfg {
bool translateDxbc(const uint8_t*, uint32_t, std::vector<uint32_t>&, bool) { return false; }
}

namespace {

void fill() {
#define SET(name) vkd.name = vk##name
    SET(AllocateDescriptorSets); SET(AllocateMemory); SET(BindBufferMemory); SET(BindImageMemory);
    SET(CmdBindDescriptorSets); SET(CmdBindPipeline); SET(CmdCopyImage); SET(CmdDispatch); SET(CmdPipelineBarrier);
    SET(CreateBuffer); SET(CreateComputePipelines); SET(CreateDescriptorPool); SET(CreateDescriptorSetLayout);
    SET(CreateImage); SET(CreateImageView); SET(CreatePipelineLayout); SET(CreateSampler); SET(CreateShaderModule);
    SET(DestroyBuffer); SET(DestroyDescriptorPool); SET(DestroyDescriptorSetLayout); SET(DestroyImage);
    SET(DestroyImageView); SET(DestroyPipeline); SET(DestroyPipelineLayout); SET(DestroySampler);
    SET(DestroyShaderModule); SET(FreeMemory); SET(GetBufferMemoryRequirements); SET(GetImageMemoryRequirements);
    SET(GetPhysicalDeviceMemoryProperties); SET(MapMemory); SET(UnmapMemory); SET(UpdateDescriptorSets);
    SET(CmdClearColorImage);
#undef SET
}

void toGeneral(VkCommandBuffer cmd, VkImage image) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                           VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

}

int main(int argc, char** argv) {
    if (argc != 10) {
        std::fprintf(stderr, "usage: refchain <dll> <cache> <frames.rgba> <out.rgba> <w> <h> <count> <flow percent> <added frames 1..3>\n");
        return 2;
    }
    const uint32_t w = static_cast<uint32_t>(std::atoi(argv[5])), h = static_cast<uint32_t>(std::atoi(argv[6]));
    const uint32_t count = static_cast<uint32_t>(std::atoi(argv[7])), adds = static_cast<uint32_t>(std::atoi(argv[9]));
    const float flow = static_cast<float>(std::atof(argv[8]) / 100.0);
    fill();
    vk::Gpu gpu;
    if (lsfg::buildCache(argv[1], argv[2], false) != lsfg::DllStatus::Ok) return 1;
    const lsfg::Device device(gpu.device, gpu.physical);
    const lsfg::LsfgShaders shaders(device, argv[2]);
    lsfg::LsfgChain chain(device, shaders, {w, h}, VK_FORMAT_R8G8B8A8_UNORM, flow, {0, 0}, false);
    if (!shaders.IsValid() || !chain.Valid()) return 1;
    const VkDeviceSize bytes = VkDeviceSize(w) * h * 4;
    const vk::Memory up = gpu.buffer(bytes), down = gpu.buffer(bytes);
    const vk::Picture out = gpu.picture(w, h, VK_FORMAT_R8G8B8A8_UNORM);
    for (uint32_t k = 0; k < adds; k++) chain.SetTarget(device, adds, k, 0, out.view);
    std::ifstream in(argv[3], std::ios::binary);
    std::ofstream to(argv[4], std::ios::binary);
    for (uint32_t n = 0; n < count; n++) {
        in.read(static_cast<char*>(up.at), static_cast<std::streamsize>(bytes));
        auto& frame = chain.Input(n);
        gpu.begin();
        if (frame.Layout() == VK_IMAGE_LAYOUT_UNDEFINED) toGeneral(gpu.cmd, frame.Handle());
        frame.SetLayout(VK_IMAGE_LAYOUT_GENERAL);
        vk::Picture p;
        p.image = frame.Handle(), p.w = w, p.h = h;
        gpu.copy(up, p, false);
        gpu.barrier();
        chain.DispatchShared(gpu.cmd, n);
        gpu.end();
        for (uint32_t k = 0; n && k < adds; k++) {
            gpu.begin();
            toGeneral(gpu.cmd, out.image);
            chain.DispatchGeneration(gpu.cmd, n, adds, k, 0, out.image, {w, h});
            gpu.barrier();
            gpu.copy(down, out, true);
            gpu.end();
            to.write(static_cast<const char*>(down.at), static_cast<std::streamsize>(bytes));
        }
    }
    return 0;
}
