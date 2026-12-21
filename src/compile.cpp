// compile.cpp - SPIR-V to FGNG's shader file (.ngs) and graph pack (.ngp), as a library.
// SPDX-License-Identifier: GPL-3.0-or-later
// After tools/ngsc.c and tools/ngpack.py of FGNG (github.com/Swordpdf/ps5-fgng, GPL-3.0-or-later).
#include "compile.h"

#include <cstddef>
#include <cstring>

extern "C" {
#include "psbc_compile.h"
}

namespace lsfgconv {

namespace {

constexpr uint32_t kHigh = 2, kNoSlot = 0xffffffffu, kShaderMagic = 0x3153474eu, kPackMagic = 0x3150474eu;

struct ShaderHeader {
    uint32_t magic, headerBytes, codeBytes, wave, workgroup[3], rsrc1, rsrc2, rsrc3, userWords, tableWord, tableBytes,
        high, bindings, sourceHash;
};
static_assert(sizeof(ShaderHeader) == 64);

struct TableEntry {
    uint8_t binding, type;
    uint16_t stride;
    uint32_t offset;
};
static_assert(sizeof(TableEntry) == 8);

enum : uint8_t { kUniform = 1, kSampled = 2, kStorage = 4 };

std::vector<TableEntry> reflect(const std::vector<uint32_t>& w, uint32_t local[3]) {
    std::vector<uint32_t> kind(w[3]), pointee(w[3]), number(w[3], kNoSlot);
    std::vector<TableEntry> table;
    for (int turn = 0; turn < 2; turn++)
        for (size_t i = 5; i < w.size(); i += w[i] >> 16) {
            const uint32_t op = w[i] & 0xffff;
            const uint32_t* a = &w[i + 1];
            if (!turn) {
                if (op == 71 && a[1] == 33) number[a[0]] = a[2];
                if (op == 25 && a[6] == 2) kind[a[0]] = kStorage;
                if (op == 27) kind[a[0]] = kSampled;
                if (op == 30) kind[a[0]] = kUniform;
                if (op == 32) pointee[a[0]] = a[2];
                if (op == 16 && a[1] == 17) std::memcpy(local, a + 2, 12);
            } else if (op == 59 && number[a[1]] != kNoSlot) {
                TableEntry e{};
                e.binding = static_cast<uint8_t>(number[a[1]]);
                e.type = static_cast<uint8_t>(kind[pointee[a[0]]]);
                e.stride = e.type == kSampled ? 48 : e.type == kStorage ? 32 : 16;
                table.push_back(e);
            }
        }
    for (size_t i = 1; i < table.size(); i++)
        for (size_t j = i; j && table[j].binding < table[j - 1].binding; j--) std::swap(table[j], table[j - 1]);
    uint32_t at = 0;
    for (TableEntry& e : table) e.offset = at, at += e.stride;
    return table;
}

std::vector<uint32_t> plain(const std::vector<uint32_t>& w) {
    std::vector<uint32_t> out(w.begin(), w.begin() + 5);
    for (size_t i = 5; i < w.size(); i += w[i] >> 16) {
        const bool quiet = w[i] == (2u << 16 | 17u) && (w[i + 1] == 25 || w[i + 1] == 49 || w[i + 1] == 50 || w[i + 1] == 56);
        if (!quiet) out.insert(out.end(), w.begin() + static_cast<long>(i), w.begin() + static_cast<long>(i + (w[i] >> 16)));
    }
    return out;
}

bool registerValue(const PsbcShaderMetadata& m, uint32_t index, uint32_t& value) {
    for (uint32_t i = 0; i < m.shader_register_count; i++)
        if (m.shader_registers[i].offset == index) {
            value = m.shader_registers[i].value;
            return true;
        }
    return false;
}

template <typename T>
void add(std::vector<uint8_t>& out, const T& v) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof v);
}

void align(std::vector<uint8_t>& out, size_t to) {
    while (out.size() % to) out.push_back(0);
}

}

Compiler::Compiler() { psbc_init(); }
Compiler::~Compiler() { psbc_shutdown(); }

Compiled Compiler::compile(const std::vector<uint32_t>& source) const {
    Compiled out;
    const std::vector<uint32_t> spirv = plain(source);
    uint32_t local[3] = {0, 0, 0};
    const std::vector<TableEntry> table = reflect(spirv, local);
    PsbcCompileOptions o;
    std::memset(&o, 0, sizeof o);
    o.target = PSBC_TARGET_PS5;
    o.stage = PSBC_STAGE_COMPUTE;
    o.entrypoint = "main";
    o.optimise = true;
    o.address32_hi = kHigh;
    for (size_t i = 0; i < table.size(); i++) {
        PsbcDescriptorBinding& b = o.descriptor_bindings[i];
        b.binding = table[i].binding;
        b.type = table[i].type == kUniform   ? PSBC_DESCRIPTOR_UNIFORM_BUFFER
                 : table[i].type == kSampled ? PSBC_DESCRIPTOR_COMBINED_IMAGE_SAMPLER
                                             : PSBC_DESCRIPTOR_STORAGE_IMAGE;
        b.array_size = 1, b.offset = table[i].offset, b.stride = table[i].stride;
    }
    o.descriptor_binding_count = static_cast<uint32_t>(table.size());
    PsbcShaderOutput r;
    std::memset(&r, 0, sizeof r);
    const PsbcResult rc = psbc_compile_shader(spirv.data(), spirv.size() * 4, &o, &r);
    if (rc != PSBC_RESULT_OK) {
        out.refused = psbc_result_string(rc);
        return out;
    }
    const PsbcShaderMetadata& m = r.metadata;
    ShaderHeader h;
    std::memset(&h, 0, sizeof h);
    const auto refuse = [&](const char* why) {
        if (out.refused.empty()) out.refused = why;
    };
    if (m.hardware_stage != PSBC_HW_STAGE_COMPUTE) refuse("not a compute shader");
    if (m.scratch_valid) refuse("needs scratch memory");
    if (m.compute_grid_size_valid) refuse("reads gl_NumWorkGroups");
    if (m.compute_private_stride) refuse("needs private memory");
    if (m.unresolved_fields & ~static_cast<uint32_t>(PSBC_UNRESOLVED_PROGRAM_CHECKSUM)) refuse("an unresolved field");
    if (std::memcmp(m.compute_workgroup_size, local, sizeof local)) refuse("another workgroup size");
    if (m.address32_hi != kHigh || m.user_sgpr_count > 16) refuse("unexpected metadata");
    if (!r.machine_code || !r.machine_code_size || r.machine_code_size % 4) refuse("no machine code");
    if (!registerValue(m, 0x212, h.rsrc1) || !registerValue(m, 0x213, h.rsrc2) || !registerValue(m, 0x228, h.rsrc3))
        refuse("no COMPUTE_PGM_RSRC");
    if (h.rsrc2 & 1) refuse("asks for scratch memory");
    if (m.compute_lds_bytes && ((h.rsrc2 >> 15) & 0x1ff) * 512 < m.compute_lds_bytes) refuse("shared memory not asked for");
    h.magic = kShaderMagic;
    h.codeBytes = static_cast<uint32_t>(r.machine_code_size);
    h.wave = m.compute_wave_size;
    std::memcpy(h.workgroup, local, sizeof local);
    h.userWords = m.user_sgpr_count;
    h.tableWord = m.descriptor_set0_valid ? m.descriptor_set0_user_data_dword : kNoSlot;
    h.high = kHigh;
    std::vector<TableEntry> kept;
    for (const TableEntry& e : table)
        for (uint32_t j = 0; j < m.descriptor_binding_count; j++)
            if (m.descriptor_bindings[j].binding == e.binding) {
                if (m.descriptor_bindings[j].offset != e.offset || m.descriptor_bindings[j].stride != e.stride)
                    refuse("the table layout changed");
                kept.push_back(e);
                h.tableBytes = e.offset + e.stride;
                break;
            }
    h.bindings = static_cast<uint32_t>(kept.size());
    h.headerBytes = static_cast<uint32_t>((sizeof h + kept.size() * sizeof(TableEntry) + 15) / 16 * 16);
    uint32_t hash = 0x811c9dc5u;
    for (size_t i = 0; i < spirv.size() * 4; i++)
        hash = (hash ^ reinterpret_cast<const uint8_t*>(spirv.data())[i]) * 0x01000193u;
    h.sourceHash = hash;
    out.codeBytes = h.codeBytes, out.wave = h.wave, out.sharedBytes = m.compute_lds_bytes, out.bindings = h.bindings;
    out.vectorRegisters = ((h.rsrc1 & 63) + 1) * (h.wave == 32 ? 8 : 4);
    out.scalarRegisters = 106;
    if (out.refused.empty()) {
        add(out.file, h);
        for (const TableEntry& e : kept) add(out.file, e);
        align(out.file, 16);
        const uint8_t* code = reinterpret_cast<const uint8_t*>(r.machine_code);
        out.file.insert(out.file.end(), code, code + h.codeBytes);
    }
    psbc_free_output(&r);
    return out;
}

void mergeShaders(Graph& g, std::vector<Compiled>& shaders) {
    std::vector<uint32_t> to(shaders.size());
    std::vector<Compiled> kept;
    std::vector<GraphShader> sources;
    const auto same = [](const Compiled& a, const Compiled& b) {
        constexpr size_t hash = offsetof(ShaderHeader, sourceHash);
        return a.file.size() == b.file.size() && !std::memcmp(a.file.data(), b.file.data(), hash) &&
               !std::memcmp(a.file.data() + sizeof(ShaderHeader), b.file.data() + sizeof(ShaderHeader),
                            a.file.size() - sizeof(ShaderHeader));
    };
    for (size_t i = 0; i < shaders.size(); i++) {
        size_t at = 0;
        while (at < kept.size() && !same(kept[at], shaders[i])) at++;
        to[i] = static_cast<uint32_t>(at);
        if (at < kept.size()) continue;
        kept.push_back(std::move(shaders[i]));
        sources.push_back(std::move(g.shaders[i]));
    }
    shaders = std::move(kept), g.shaders = std::move(sources);
    for (List& l : g.lists)
        for (Pass& p : l.passes) p.shader = to[p.shader];
}

std::vector<uint8_t> writePack(const Graph& g, const std::vector<Compiled>& shaders) {
    std::vector<uint8_t> out(96);
    const auto place = [&](const std::vector<uint8_t>& part, size_t to) {
        align(out, to);
        const uint32_t at = static_cast<uint32_t>(out.size());
        out.insert(out.end(), part.begin(), part.end());
        return at;
    };
    std::vector<uint8_t> images, places, lists, passes, binds;
    for (const Image& i : g.images) {
        add(images, static_cast<uint16_t>(i.size.w)), add(images, static_cast<uint16_t>(i.size.h));
        add(images, static_cast<uint8_t>(i.format)), add(images, static_cast<uint8_t>(i.role)), add(images, uint16_t{0});
    }
    uint32_t h[24] = {};
    h[8] = place(images, 4);
    for (const Compiled& s : shaders) {
        add(places, place(s.file, 16));
        add(places, static_cast<uint32_t>(s.file.size()));
    }
    h[10] = place(places, 4);
    uint32_t passCount = 0, bindCount = 0;
    for (const List& l : g.lists) {
        add(lists, static_cast<uint8_t>(l.added)), add(lists, static_cast<uint8_t>(l.state)), add(lists, uint16_t{0});
        add(lists, passCount), add(lists, static_cast<uint32_t>(l.passes.size()));
        for (const Pass& p : l.passes) {
            add(passes, static_cast<uint16_t>(p.shader)), add(passes, static_cast<uint16_t>(p.groupsX));
            add(passes, static_cast<uint16_t>(p.groupsY)), add(passes, static_cast<uint16_t>(p.binds.size()));
            add(passes, bindCount);
            for (const Bind& b : p.binds) {
                add(binds, static_cast<uint8_t>(b.binding)), add(binds, static_cast<uint8_t>(b.use));
                add(binds, static_cast<uint8_t>(b.use == Use::Read && b.zeroEdge)), add(binds, uint8_t{0});
                add(binds, static_cast<uint16_t>(b.use == Use::Block ? 0 : b.image)), add(binds, uint16_t{0});
            }
            bindCount += static_cast<uint32_t>(p.binds.size());
        }
        passCount += static_cast<uint32_t>(l.passes.size());
    }
    h[12] = place(lists, 4), h[14] = place(passes, 4), h[16] = place(binds, 4), h[18] = place(g.block, 4);
    h[0] = kPackMagic, h[1] = sizeof h, h[2] = static_cast<uint32_t>(out.size());
    h[4] = g.frame.w, h[5] = g.frame.h, h[6] = g.states;
    h[7] = static_cast<uint32_t>(g.images.size()), h[9] = static_cast<uint32_t>(shaders.size());
    h[11] = static_cast<uint32_t>(g.lists.size()), h[13] = passCount, h[15] = bindCount;
    h[17] = static_cast<uint32_t>(g.block.size()), h[19] = g.phaseAt;
    std::memcpy(out.data(), h, sizeof h);
    uint32_t sum = 2166136261u;
    for (size_t i = 0; i < out.size(); i++) sum = (sum ^ (i >= 12 && i < 16 ? 0u : out[i])) * 16777619u;
    std::memcpy(out.data() + 12, &sum, 4);
    return out;
}

}
