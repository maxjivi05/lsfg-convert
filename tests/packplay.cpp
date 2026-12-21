// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <array>
#include <map>

#include "vk.h"
#define _Static_assert static_assert
extern "C" {
#include "common/ng_pack.h"
}

namespace {

constexpr VkFormat kFormats[] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16_SFLOAT};

int run(int argc, char** argv) {
    if (argc < 7) {
        std::fprintf(stderr, "usage: packplay <pack.ngp> <spv folder> <frames.rgba> <out.rgba> <frame count> <phase>...\n");
        return 2;
    }
    const std::vector<uint8_t> file = vk::load(argv[1]);
    const auto* h = reinterpret_cast<const ngp_header*>(file.data());
    const auto* images = reinterpret_cast<const ngp_image*>(file.data() + h->images_at);
    const auto* lists = reinterpret_cast<const ngp_list*>(file.data() + h->lists_at);
    const auto* passes = reinterpret_cast<const ngp_pass*>(file.data() + h->passes_at);
    const auto* binds = reinterpret_cast<const ngp_bind*>(file.data() + h->binds_at);
    const vk::Gpu gpu;
    const uint32_t frames = static_cast<uint32_t>(std::atoi(argv[5]));
    std::vector<float> phases;
    for (int i = 6; i < argc; i++) phases.push_back(static_cast<float>(std::atof(argv[i])));
    const size_t frameBytes = size_t(h->frame_w) * h->frame_h * 4;
    std::ifstream input(argv[3], std::ios::binary);
    std::ofstream output(argv[4], std::ios::binary);

    std::vector<vk::Picture> work(h->image_count);
    for (uint32_t i = 0; i < h->image_count; i++)
        if (images[i].role == NGP_WORK) work[i] = gpu.picture(images[i].width, images[i].height, kFormats[images[i].format]);
    std::array<vk::Picture, 2> shown{gpu.picture(h->frame_w, h->frame_h, kFormats[0]), gpu.picture(h->frame_w, h->frame_h, kFormats[0])};
    const vk::Picture added = gpu.picture(h->frame_w, h->frame_h, kFormats[0]);
    const vk::Memory up = gpu.buffer(frameBytes), down = gpu.buffer(frameBytes);
    std::vector<vk::Memory> blocks;
    for (size_t k = 0; k <= phases.size(); k++) {
        blocks.push_back(gpu.buffer(h->block_bytes));
        std::memcpy(blocks[k].at, file.data() + h->block_at, h->block_bytes);
        if (k) std::memcpy(static_cast<uint8_t*>(blocks[k].at) + h->phase_at, &phases[k - 1], 4);
    }
    const VkSampler clamp = gpu.sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE), zero = gpu.sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER);
    std::map<uint32_t, vk::Gpu::Program> programs;
    for (uint32_t p = 0; p < h->pass_count; p++) {
        if (programs.count(passes[p].shader)) continue;
        std::vector<VkDescriptorSetLayoutBinding> layout;
        for (uint32_t b = 0; b < passes[p].bind_count; b++) {
            const ngp_bind& x = binds[passes[p].first_bind + b];
            layout.push_back({x.binding, x.kind == NGP_BLOCK ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : x.kind == NGP_READ ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                              1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        }
        programs[passes[p].shader] = gpu.program(vk::load(std::string(argv[2]) + "/" + std::to_string(passes[p].shader) + ".spv"), layout);
    }
    gpu.begin();
    for (const auto& w : work) if (w.image) gpu.clear(w);
    for (const auto& s : shown) gpu.clear(s);
    gpu.clear(added);
    gpu.end();

    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP, 2, 0};
    VkQueryPool queries;
    vk::ok(vkCreateQueryPool(gpu.device, &qi, nullptr, &queries), "queries");
    std::array<std::vector<double>, 2> times;
    uint32_t state = 0;
    for (uint32_t n = 0; n < frames; n++) {
        input.read(static_cast<char*>(up.at), static_cast<std::streamsize>(frameBytes));
        if (!input) throw std::runtime_error("too few frames");
        const vk::Picture &newer = shown[n & 1], &older = shown[~n & 1];
        state = (state + h->states - 1) % h->states;
        gpu.begin();
        gpu.copy(up, newer, false);
        gpu.end();
        for (size_t k = 0; k <= (n ? phases.size() : 0); k++) {
            const ngp_list* l = lists;
            while (l->state != state || (l->kind == NGP_ADDED_LIST) != (k > 0)) l++;
            const VkDescriptorPool pool = gpu.sets(l->pass_count);
            gpu.begin();
            vkCmdResetQueryPool(gpu.cmd, queries, 0, 2);
            vkCmdWriteTimestamp(gpu.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queries, 0);
            for (uint32_t p = l->first_pass; p < l->first_pass + l->pass_count; p++) {
                const ngp_pass& pass = passes[p];
                const auto& program = programs.at(pass.shader);
                const VkDescriptorSet set = gpu.set(pool, program.set);
                std::vector<VkDescriptorImageInfo> info(pass.bind_count);
                const VkDescriptorBufferInfo block{blocks[k].buffer, 0, h->block_bytes};
                std::vector<VkWriteDescriptorSet> writes;
                for (uint32_t b = 0; b < pass.bind_count; b++) {
                    const ngp_bind& x = binds[pass.first_bind + b];
                    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, x.binding, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &block, nullptr};
                    if (x.kind != NGP_BLOCK) {
                        const uint32_t role = images[x.image].role;
                        const vk::Picture& at = role == NGP_WORK ? work[x.image] : role == NGP_NEWER ? newer : role == NGP_OLDER ? older : added;
                        info[b] = {x.edge ? zero : clamp, at.view, VK_IMAGE_LAYOUT_GENERAL};
                        w.descriptorType = x.kind == NGP_READ ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                        w.pImageInfo = &info[b];
                    }
                    writes.push_back(w);
                }
                vkUpdateDescriptorSets(gpu.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
                vkCmdBindPipeline(gpu.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline);
                vkCmdBindDescriptorSets(gpu.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, program.layout, 0, 1, &set, 0, nullptr);
                vkCmdDispatch(gpu.cmd, pass.groups_x, pass.groups_y, 1);
                gpu.barrier();
            }
            vkCmdWriteTimestamp(gpu.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, queries, 1);
            if (k) gpu.copy(down, added, true);
            gpu.end();
            uint64_t stamps[2];
            vk::ok(vkGetQueryPoolResults(gpu.device, queries, 0, 2, sizeof stamps, stamps, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT), "stamps");
            times[k > 0].push_back(static_cast<double>(stamps[1] - stamps[0]) * gpu.period / 1e6);
            if (k) output.write(static_cast<const char*>(down.at), static_cast<std::streamsize>(frameBytes));
            vkDestroyDescriptorPool(gpu.device, pool, nullptr);
        }
    }
    for (auto& t : times) std::sort(t.begin(), t.end());
    std::printf("%s: median %.3f ms a frame, %.3f ms an added frame\n", gpu.name.c_str(), times[0][times[0].size() / 2],
                times[1].empty() ? 0.0 : times[1][times[1].size() / 2]);
    return 0;
}

}

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "packplay: %s\n", e.what());
        return 1;
    }
}
