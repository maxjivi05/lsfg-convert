// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <random>

#include "../src/dll.h"
#include "../src/spirv_rewrite.h"
#include "vk.h"

using namespace lsfgconv;

namespace {

constexpr uint32_t kW = 64, kH = 48, kLayers = 12;

struct Variable {
    uint32_t binding = 0, count = 1, format = 0;
    bool sampler = false, storage = false, block = false, arrayed = false;
};

std::vector<Variable> reflect(const std::vector<uint32_t>& w) {
    struct Type {
        uint32_t op = 0, a = 0, b = 0, format = 0;
        bool storage = false, arrayed = false;
    };
    std::map<uint32_t, Type> types;
    std::map<uint32_t, uint32_t> values, numbers;
    std::vector<Variable> out;
    for (size_t i = 5; i < w.size(); i += w[i] >> 16) {
        const uint32_t op = w[i] & 0xffff, *a = &w[i + 1];
        if (op == 71 && a[1] == 33) numbers[a[0]] = a[2];
        if (op == 43) values[a[1]] = a[2];
        if (op == 25) types[a[0]] = {op, 0, 0, a[7], a[6] == 2, a[4] != 0};
        if (op == 26 || op == 30) types[a[0]].op = op;
        if (op == 28) types[a[0]] = {op, a[1], values[a[2]], 0, false, false};
        if (op == 32) types[a[0]] = {op, a[2], 0, 0, false, false};
        if (op == 59 && numbers.count(a[1])) {
            Type t = types[types[a[0]].a];
            Variable v;
            v.binding = numbers[a[1]];
            if (t.op == 28) v.count = t.b, t = types[t.a];
            v.sampler = t.op == 26, v.block = t.op == 30, v.storage = t.storage, v.arrayed = t.arrayed, v.format = t.format;
            out.push_back(v);
        }
    }
    return out;
}

VkFormat vkFormat(uint32_t f) {
    switch (f) {
    case 2: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case 7: return VK_FORMAT_R16G16_SFLOAT;
    case 9: return VK_FORMAT_R16_SFLOAT;
    case 14: return VK_FORMAT_R16_UNORM;
    case 15: return VK_FORMAT_R8_UNORM;
    default: return VK_FORMAT_R8G8B8A8_UNORM;
    }
}

double halfValue(uint32_t h) {
    const uint32_t e = h >> 10 & 31, m = h & 1023;
    const double v = e == 31 ? (m ? NAN : INFINITY) : e ? std::ldexp(1024.0 + m, static_cast<int>(e) - 25) : std::ldexp(m, -24);
    return h & 0x8000 ? -v : v;
}

std::vector<uint8_t> bytes(const std::vector<uint32_t>& w) {
    const auto* p = reinterpret_cast<const uint8_t*>(w.data());
    return {p, p + w.size() * 4};
}

class Bench {
public:
    vk::Gpu gpu;
    vk::Memory block = gpu.buffer(48), move = gpu.buffer(VkDeviceSize(kW) * kH * kLayers * 8);
    VkSampler black = gpu.sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER), white = gpu.sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, true),
              clamp = gpu.sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    std::map<std::pair<uint32_t, uint32_t>, vk::Picture> inputs[2];
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, VkImageView> slices;
    std::mt19937 random{7};
    size_t compared = 0, wrong = 0, notNumbers = 0;
    double gap = 0;
    bool useWhite = true;

    vk::Picture& input(uint32_t binding, uint32_t element, bool arrayed) {
        const auto key = std::make_pair(binding, element);
        auto& pool = inputs[arrayed];
        if (pool.count(key)) return pool[key];
        const bool motion = binding == 24 || binding == 34 || binding == 44 || binding == 54 || binding == 58 || binding == 70 || binding == 82 || binding == 94 || binding == 106;
        const vk::Picture p = gpu.picture(kW, kH, motion ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM, arrayed ? kLayers : 1, arrayed);
        const size_t n = size_t(kW) * kH * p.layers;
        if (motion) {
            static const uint16_t half[] = {0x0000, 0x3400, 0x3800, 0x3a00, 0x3c00, 0xb800, 0xbc00, 0x4000};
            auto* h = static_cast<uint16_t*>(move.at);
            for (size_t i = 0; i < n * 4; i++) h[i] = half[random() & 7];
        } else {
            auto* c = static_cast<uint8_t*>(move.at);
            for (size_t i = 0; i < n * 4; i++) c[i] = static_cast<uint8_t>(random());
        }
        gpu.begin();
        gpu.clear(p);
        gpu.barrier();
        gpu.copy(move, p, false);
        gpu.end();
        return pool[key] = p;
    }

    VkImageView slice(uint32_t binding, uint32_t element, uint32_t layer, bool arrayed) {
        const vk::Picture& p = input(binding, element, arrayed);
        if (!arrayed) return p.view;
        VkImageView& v = slices[{binding, element, layer}];
        if (v) return v;
        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = p.image, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = p.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
        vk::ok(vkCreateImageView(gpu.device, &vi, nullptr, &v), "slice");
        return v;
    }

    std::vector<uint8_t> read(const vk::Picture& p) {
        gpu.begin();
        gpu.barrier();
        gpu.copy(move, p, true);
        gpu.end();
        const auto* c = static_cast<const uint8_t*>(move.at);
        return {c, c + size_t(p.w) * p.h * p.layers * vk::texel(p.format)};
    }

    void drop(const vk::Picture& p) {
        vkDestroyImageView(gpu.device, p.view, nullptr);
        vkDestroyImage(gpu.device, p.image, nullptr);
        vkFreeMemory(gpu.device, p.memory, nullptr);
    }

    struct Slot {
        uint32_t binding;
        VkDescriptorType type;
        std::vector<VkDescriptorImageInfo> images;
    };

    void run(const std::vector<uint32_t>& words, const std::vector<Slot>& slots, const uint32_t* push, const std::vector<vk::Picture>& outs) {
        std::vector<VkDescriptorSetLayoutBinding> layout;
        for (const Slot& s : slots) layout.push_back({s.binding, s.type, std::max(1u, static_cast<uint32_t>(s.images.size())), VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        const auto program = gpu.program(bytes(words), layout, push ? 12 : 0);
        const VkDescriptorPool pool = gpu.sets(16);
        const VkDescriptorSet set = gpu.set(pool, program.set);
        const VkDescriptorBufferInfo b{block.buffer, 0, 48};
        std::vector<VkWriteDescriptorSet> writes;
        for (const Slot& s : slots)
            writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, s.binding, 0, std::max(1u, static_cast<uint32_t>(s.images.size())), s.type, s.images.data(), &b, nullptr});
        vkUpdateDescriptorSets(gpu.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        gpu.begin();
        for (const auto& o : outs) gpu.clear(o);
        gpu.barrier();
        vkCmdBindPipeline(gpu.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, program.pipeline);
        vkCmdBindDescriptorSets(gpu.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, program.layout, 0, 1, &set, 0, nullptr);
        if (push) vkCmdPushConstants(gpu.cmd, program.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 12, push);
        vkCmdDispatch(gpu.cmd, 8, 12, 1);
        gpu.end();
        vkDestroyDescriptorPool(gpu.device, pool, nullptr);
        vkDestroyPipeline(gpu.device, program.pipeline, nullptr);
        vkDestroyPipelineLayout(gpu.device, program.layout, nullptr);
        vkDestroyDescriptorSetLayout(gpu.device, program.set, nullptr);
    }

    int difference(const std::vector<uint32_t>& source, const uint32_t push[3], uint32_t index, bool fine, size_t& stored) {
        Specialise spec;
        spec.push = {{0, push[0]}, {4, push[1]}, {8, push[2]}};
        spec.uniform = {{4, index}, {8, 0}, {12, 0}};
        if (useWhite) spec.whiteBorder = {2};
        spec.fineWeights = fine;
        const Shader after = rewrite(source, spec);
        float values[12] = {0.375f, 0, 0, 0, 1.5f, 0.5f};
        std::memcpy(&values[1], &index, 4);
        std::memcpy(block.at, values, sizeof values);

        const std::vector<Variable> variables = reflect(source);
        std::vector<Slot> before;
        std::map<std::pair<uint32_t, uint32_t>, vk::Picture> made;
        std::vector<vk::Picture> all;
        for (const Variable& v : variables) {
            Slot s{v.binding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {}};
            if (v.sampler) {
                s.type = VK_DESCRIPTOR_TYPE_SAMPLER;
                s.images.push_back({v.binding == 1 ? black : v.binding == 2 ? (useWhite ? white : black) : clamp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
            } else if (v.storage) {
                s.type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                for (uint32_t e = 0; e < v.count; e++) {
                    const vk::Picture p = made[{v.binding, e}] = gpu.picture(kW, kH, vkFormat(v.format), v.arrayed ? kLayers : 1, v.arrayed);
                    all.push_back(p);
                    s.images.push_back({VK_NULL_HANDLE, p.view, VK_IMAGE_LAYOUT_GENERAL});
                }
            } else if (!v.block) {
                s.type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                for (uint32_t e = 0; e < v.count; e++) s.images.push_back({VK_NULL_HANDLE, input(v.binding, e, v.arrayed).view, VK_IMAGE_LAYOUT_GENERAL});
            }
            before.push_back(std::move(s));
        }
        run(source, before, push, all);

        std::vector<Slot> slots;
        std::vector<vk::Picture> own;
        for (uint32_t n = 0; n < after.resources.size(); n++) {
            const Resource& r = after.resources[n];
            Slot s{n, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, {}};
            if (r.use != Use::Block) {
                const auto v = std::find_if(variables.begin(), variables.end(), [&](const Variable& x) { return x.binding == r.binding; });
                if (r.use == Use::Read) {
                    s.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    s.images.push_back({r.sampler == 3 ? clamp : black, slice(r.binding, r.element, r.layer, v->arrayed), VK_IMAGE_LAYOUT_GENERAL});
                } else {
                    s.type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                    own.push_back(gpu.picture(kW, kH, vkFormat(v->format)));
                    s.images.push_back({VK_NULL_HANDLE, own.back().view, VK_IMAGE_LAYOUT_GENERAL});
                }
            }
            slots.push_back(std::move(s));
        }
        run(after.words, slots, nullptr, own);
        int worst = 0;
        size_t k = 0;
        for (const Resource& r : after.resources) {
            if (r.use != Use::Write) continue;
            const vk::Picture& p = made.at({r.binding, r.element});
            const std::vector<uint8_t> a = read(p), b = read(own[k++]);
            const size_t at = b.size() * r.layer;
            const bool wide = p.format != VK_FORMAT_R8G8B8A8_UNORM && p.format != VK_FORMAT_R8_UNORM;
            for (size_t i = 0; i < b.size(); i += wide ? 2 : 1) {
                const int d = wide ? std::abs((a.at(at + i) | a.at(at + i + 1) << 8) - (b[i] | b[i + 1] << 8)) : std::abs(a.at(at + i) - b[i]);
                worst = std::max(worst, d);
                if (d) {
                    const uint32_t x = a.at(at + i) | (wide ? a.at(at + i + 1) << 8 : 0), y = b[i] | (wide ? b[i + 1] << 8 : 0);
                    const double g = p.format == VK_FORMAT_R16_UNORM ? d / 65535.0 : wide ? std::fabs(halfValue(x) - halfValue(y)) : d / 255.0;
                    if (std::isfinite(g)) gap = std::max(gap, g);
                    else notNumbers++;
                }
                compared++, wrong += d != 0;
            }
            stored += std::any_of(b.begin(), b.end(), [](uint8_t c) { return c != 0; });
        }
        for (const auto& p : all) drop(p);
        for (const auto& p : own) drop(p);
        return worst;
    }
};

}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    try {
        const std::vector<uint8_t> file = vk::load(argv[1]);
        const auto shaders = readShaders(file.data(), file.size());
        bool fine = true, white = true;
        for (int i = 2; i < argc; i++) {
            if (!std::strcmp(argv[i], "--hardware-weights")) fine = false;
            if (!std::strcmp(argv[i], "--black-border")) white = false;
        }
        Bench bench;
        bench.useWhite = white;
        size_t cases = 0, exact = 0, skipped = 0, stored = 0;
        std::map<uint32_t, std::array<double, 4>> off;
        for (const auto& [id, blob] : shaders) {
            if (!blob.spirv() || id >= kNamed) continue;
            const auto words = blob.words();
            for (uint32_t step = 0; step < 10; step++)
                for (uint32_t first = 0; first < 2; first++)
                    for (uint32_t direction = 0; direction < 2; direction++)
                        for (uint32_t index = 0; index < 2; index++) {
                            const uint32_t push[3] = {first, step, direction};
                            try {
                                bench.gap = 0, bench.notNumbers = 0;
                                const size_t was = bench.wrong;
                                const int d = bench.difference(words, push, index, fine, stored);
                                cases++;
                                if (d == 0) exact++;
                                else {
                                    auto& o = off[id];
                                    o = {std::max(o[0], double(d)), std::max(o[1], bench.gap), o[2] + double(bench.wrong - was), o[3] + double(bench.notNumbers)};
                                }
                            } catch (const Error&) {
                                skipped++;
                            }
                        }
        }
        std::printf("%s: %zu cases, %zu byte for byte, %zu outside the arrays, %zu images with content\n", bench.gpu.name.c_str(), cases, exact, skipped, stored);
        std::printf("%zu of %zu values differ\n", bench.wrong, bench.compared);
        for (const auto& [id, d] : off) std::printf("  shader %u: %.0f values, largest %.0f steps, %.6f in value, %.0f not numbers\n", id, d[2], d[0], d[1], d[3]);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "equiv: %s\n", e.what());
        return 1;
    }
}
