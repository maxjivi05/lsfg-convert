// SPDX-License-Identifier: GPL-3.0-or-later
#include "spirv_rewrite.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <tuple>
#include <unordered_map>

namespace lsfgconv {

bool Resource::operator<(const Resource& o) const {
    return std::tie(use, binding, element, layer, sampler) <
           std::tie(o.use, o.binding, o.element, o.layer, o.sampler);
}

namespace {

enum Op : uint16_t {
    OpName = 5, OpMemberName = 6, OpExtInstImport = 11, OpExtInst = 12, OpMemoryModel = 14,
    OpEntryPoint = 15, OpExecutionMode = 16, OpCapability = 17, OpTypeVoid = 19, OpTypeBool = 20,
    OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeMatrix = 24, OpTypeImage = 25,
    OpTypeSampler = 26, OpTypeSampledImage = 27, OpTypeArray = 28, OpTypeStruct = 30,
    OpTypePointer = 32, OpConstantTrue = 41, OpConstantFalse = 42, OpConstant = 43,
    OpConstantComposite = 44, OpConstantNull = 46, OpFunction = 54, OpFunctionEnd = 56,
    OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpDecorate = 71,
    OpMemberDecorate = 72, OpVectorShuffle = 79, OpCompositeConstruct = 80, OpCompositeExtract = 81,
    OpCompositeInsert = 82, OpCopyObject = 83, OpSampledImage = 86, OpImageSampleImplicitLod = 87,
    OpImageDrefGather = 97, OpImageFetch = 95, OpImageGather = 96, OpImageRead = 98,
    OpImageWrite = 99, OpImage = 100, OpImageQuerySizeLod = 103, OpImageQuerySize = 104,
    OpImageQueryLevels = 106, OpConvertFToU = 109, OpConvertSToF = 111, OpConvertUToF = 112,
    OpUConvert = 113, OpBitcast = 124, OpIAdd = 128, OpFAdd = 129, OpISub = 130, OpFSub = 131,
    OpIMul = 132, OpFMul = 133, OpUDiv = 134, OpSDiv = 135, OpUMod = 137, OpVectorTimesScalar = 142,
    OpLogicalOr = 166, OpLogicalAnd = 167, OpLogicalNot = 168, OpSelect = 169, OpIEqual = 170,
    OpINotEqual = 171, OpUGreaterThan = 172, OpSGreaterThan = 173, OpUGreaterThanEqual = 174,
    OpULessThan = 176, OpULessThanEqual = 178, OpShiftRightLogical = 194, OpShiftLeftLogical = 196,
    OpBitwiseOr = 197, OpBitwiseAnd = 199, OpControlBarrier = 224, OpMemoryBarrier = 225,
    OpAtomicFirst = 227, OpAtomicLast = 242, OpPhi = 245, OpLoopMerge = 246, OpSelectionMerge = 247,
    OpLabel = 248, OpBranch = 249, OpBranchConditional = 250, OpSwitch = 251, OpReturn = 253,
    OpUnreachable = 255,
};

enum : uint32_t {
    StorageUniformConstant = 0, StorageUniform = 2, StoragePushConstant = 9,
    DecBufferBlock = 3, DecBinding = 33, DecDescriptorSet = 34, DecOffset = 35, DecArrayStride = 6,
    CapabilityImageQuery = 50,
};

struct Ins {
    std::vector<uint32_t> w;
    uint16_t op() const { return static_cast<uint16_t>(w[0] & 0xffff); }
};

Ins make(uint16_t op, std::vector<uint32_t> operands) {
    Ins i;
    i.w.push_back((static_cast<uint32_t>(operands.size() + 1) << 16) | op);
    i.w.insert(i.w.end(), operands.begin(), operands.end());
    return i;
}

[[noreturn]] void fail(const std::string& what) { throw Error("shader: " + what); }

bool noResult(uint16_t op) {
    switch (op) {
    case OpName: case OpMemberName: case 3: case 4: case 7: case 8: case 10: case OpMemoryModel:
    case OpEntryPoint: case OpExecutionMode: case OpCapability: case OpFunctionEnd: case OpStore:
    case 63: case OpDecorate: case OpMemberDecorate: case OpImageWrite: case OpControlBarrier:
    case OpMemoryBarrier: case 228: case OpLoopMerge: case OpSelectionMerge: case OpBranch:
    case OpBranchConditional: case OpSwitch: case 252: case OpReturn: case 254: case OpUnreachable:
    case 0: case 317: case 330: case 331: case 5632:
        return true;
    default:
        return false;
    }
}

bool resultOnly(uint16_t op) {
    return (op >= OpTypeVoid && op <= 39) || op == OpExtInstImport || op == OpLabel || op == 7 || op == 73;
}

uint32_t resultOf(const Ins& i) {
    if (noResult(i.op())) return 0;
    return resultOnly(i.op()) ? i.w[1] : i.w[2];
}

struct Words {
    size_t from, to;
};

Words idWords(const Ins& i) {
    const size_t n = i.w.size();
    switch (i.op()) {
    case OpName: case OpMemberName: case OpDecorate: case OpMemberDecorate: case 3: case 4: case 7:
    case 8: case 10: case OpCapability: case OpExtInstImport: case OpMemoryModel: case OpTypeVoid:
    case OpTypeBool: case OpTypeInt: case OpTypeFloat: case OpTypeSampler: case OpLabel:
    case OpReturn: case OpUnreachable: case OpFunctionEnd: case OpBranch: case 252:
    case 317: case 330: case 331:
        return {n, n};
    case OpExecutionMode: return {n, n};
    case OpTypeVector: case OpTypeMatrix: case OpTypeImage: return {2, 3};
    case OpTypePointer: return {3, 4};
    case OpTypeSampledImage: case OpTypeArray: case 29: case OpTypeStruct: case 33: return {2, n};
    case OpConstant: case OpConstantTrue: case OpConstantFalse: case OpConstantNull: case 1: return {1, 2};
    case OpFunction: return {1, n};
    case OpCompositeExtract: return {3, 4};
    case OpCompositeInsert: case OpVectorShuffle: return {3, 5};
    case OpLoad: return {3, 4};
    case OpVariable: return {4, n};
    case OpStore: return {1, 3};
    case OpSelectionMerge: case OpLoopMerge: return {n, n};
    case OpBranchConditional: case OpSwitch: return {1, 2};
    case OpImageWrite: return {1, n};
    default: return noResult(i.op()) ? Words{1, n} : Words{3, n};
    }
}

using Value = std::vector<std::optional<uint32_t>>;

struct Module {
    uint32_t header[5];
    std::vector<Ins> head;
    std::vector<Ins> names;
    std::vector<Ins> types;
    std::vector<Ins> body;

    uint32_t fresh() { return header[3]++; }
};

Module parse(const std::vector<uint32_t>& w) {
    if (w.size() < 5 || w[0] != 0x07230203u) fail("not SPIR-V");
    Module m;
    std::copy(w.begin(), w.begin() + 5, m.header);
    bool inBody = false;
    for (size_t i = 5; i < w.size();) {
        const uint32_t n = w[i] >> 16;
        if (n == 0 || i + n > w.size()) fail("broken SPIR-V");
        Ins ins;
        ins.w.assign(w.begin() + static_cast<long>(i), w.begin() + static_cast<long>(i + n));
        const uint16_t op = ins.op();
        if (op == OpFunction) inBody = true;
        i += n;
        if (op == 8 || op == 317) continue;
        if (inBody) m.body.push_back(ins);
        else if (op == OpCapability || op == 10 || op == OpExtInstImport || op == OpMemoryModel ||
                 op == OpEntryPoint || op == OpExecutionMode || op == 331)
            m.head.push_back(ins);
        else if (op == OpDecorate || op == OpMemberDecorate) m.names.push_back(ins);
        else if (op == OpName || op == OpMemberName || op == 3 || op == 4 || op == 7 || op == 330) continue;
        else m.types.push_back(ins);
    }
    return m;
}

struct ImageRef {
    uint32_t binding = 0, element = 0, type = 0;
};

class Rewriter {
public:
    Rewriter(const std::vector<uint32_t>& words, const Specialise& s) : m(parse(words)), spec(s) {}

    Shader run() {
        index();
        findBlocks();
        dropDeadBlocks();
        index();
        findBlocks();
        collect();
        lower();
        foldUses();
        prune();
        return finish();
    }

private:
    Module m;
    const Specialise& spec;
    std::unordered_map<uint32_t, const Ins*> def;
    std::unordered_map<uint32_t, uint32_t> bindingOf;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> memberOffset;
    std::unordered_map<uint32_t, uint32_t> arrayStride;
    std::unordered_map<uint32_t, Value> known;
    std::unordered_map<uint32_t, uint32_t> labelOf;
    std::unordered_map<uint32_t, std::vector<uint32_t>> predecessors;
    std::unordered_map<uint32_t, const Ins*> terminator;
    std::unordered_map<uint32_t, int> reach;
    uint32_t entryLabel = 0;
    std::unordered_map<uint32_t, ImageRef> images;
    std::unordered_map<uint32_t, uint32_t> samplers;
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> pairs;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, uint32_t> samplerFor;
    std::map<Resource, uint32_t> variables;
    std::vector<Resource> order;
    uint32_t glsl = 0;

    void index() {
        def.clear(), bindingOf.clear(), memberOffset.clear(), arrayStride.clear(), known.clear();
        for (const auto* part : {&m.types, &m.body})
            for (const Ins& i : *part)
                if (const uint32_t id = resultOf(i)) def[id] = &i;
        for (const Ins& i : m.head)
            if (i.op() == OpExtInstImport) {
                def[i.w[1]] = &i;
                if (!std::strncmp(reinterpret_cast<const char*>(&i.w[2]), "GLSL.std.450", 13)) glsl = i.w[1];
            }
        for (const Ins& i : m.names) {
            if (i.op() == OpDecorate && i.w[2] == DecBinding) bindingOf[i.w[1]] = i.w[3];
            if (i.op() == OpDecorate && i.w[2] == DecArrayStride) arrayStride[i.w[1]] = i.w[3];
            if (i.op() == OpDecorate && i.w[2] == DecDescriptorSet && i.w[3] != 0) fail("a second descriptor set");
            if (i.op() == OpMemberDecorate && i.w[3] == DecOffset) memberOffset[{i.w[1], i.w[2]}] = i.w[4];
        }
    }

    const Ins& at(uint32_t id) const {
        const auto it = def.find(id);
        if (it == def.end()) fail("an undefined id");
        return *it->second;
    }

    uint32_t typeOf(uint32_t id) const { return at(id).w[1]; }

    uint32_t components(uint32_t type) const {
        const Ins& t = at(type);
        return t.op() == OpTypeVector ? t.w[3] : 1;
    }

    void findBlocks() {
        labelOf.clear(), predecessors.clear(), terminator.clear(), reach.clear();
        entryLabel = 0;
        uint32_t label = 0;
        for (const Ins& i : m.body) {
            const uint16_t op = i.op();
            if (op == OpLabel) {
                label = i.w[1];
                if (!entryLabel) entryLabel = label;
            } else if (op == OpFunction && entryLabel) {
                fail("more than one function");
            } else if (const uint32_t id = resultOf(i)) {
                labelOf[id] = label;
            }
            if (op == OpLoopMerge) hasLoop = true;
            if (op == OpBranch) predecessors[i.w[1]].push_back(label), terminator[label] = &i;
            if (op == OpBranchConditional) {
                predecessors[i.w[2]].push_back(label);
                if (i.w[3] != i.w[2]) predecessors[i.w[3]].push_back(label);
                terminator[label] = &i;
            }
            if (op == OpSwitch) {
                std::set<uint32_t> to{i.w[2]};
                for (size_t k = 4; k < i.w.size(); k += 2) to.insert(i.w[k]);
                for (const uint32_t t : to) predecessors[t].push_back(label);
                terminator[label] = &i;
            }
        }
    }
    bool hasLoop = false;

    bool edgeTaken(uint32_t from, uint32_t to) {
        const Ins& t = *terminator.at(from);
        if (t.op() == OpBranch) return true;
        const Value c = eval(t.w[1]);
        if (c.size() != 1 || !c[0]) return true;
        if (t.op() == OpBranchConditional) return (*c[0] ? t.w[2] : t.w[3]) == to;
        for (size_t k = 3; k + 1 < t.w.size(); k += 2)
            if (t.w[k] == *c[0]) return t.w[k + 1] == to;
        return t.w[2] == to;
    }

    bool reachable(uint32_t label) {
        if (label == entryLabel || hasLoop) return true;
        const auto hit = reach.find(label);
        if (hit != reach.end()) return hit->second != 0;
        reach[label] = 0;
        int r = 0;
        for (const uint32_t p : predecessors[label])
            if (reachable(p) && edgeTaken(p, label)) r = 1;
        reach[label] = r;
        return r != 0;
    }

    Value eval(uint32_t id) {
        const auto hit = known.find(id);
        if (hit != known.end()) return hit->second;
        known[id] = {};
        Value v = compute(id);
        known[id] = v;
        return v;
    }

    static float asFloat(uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; }
    static uint32_t asBits(float f) { uint32_t v; std::memcpy(&v, &f, 4); return v; }

    bool is32(uint32_t type) const {
        const Ins* t = &at(type);
        if (t->op() == OpTypeVector) t = &at(t->w[2]);
        return t->op() == OpTypeBool || ((t->op() == OpTypeInt || t->op() == OpTypeFloat) && t->w[2] == 32);
    }

    std::optional<uint32_t> byteOffset(const Ins& chain, uint32_t& storage) {
        const Ins& var = at(chain.w[3]);
        if (var.op() != OpVariable) return {};
        storage = var.w[3];
        uint32_t type = at(var.w[1]).w[3], offset = 0;
        for (size_t k = 4; k < chain.w.size(); k++) {
            const Value v = eval(chain.w[k]);
            if (v.size() != 1 || !v[0]) return {};
            const Ins& t = at(type);
            if (t.op() == OpTypeStruct) {
                const auto o = memberOffset.find({type, *v[0]});
                if (o == memberOffset.end() || *v[0] + 2 >= t.w.size()) return {};
                offset += o->second;
                type = t.w[2 + *v[0]];
            } else if (t.op() == OpTypeArray) {
                offset += arrayStride[type] * *v[0];
                type = t.w[2];
            } else if (t.op() == OpTypeVector) {
                offset += 4 * *v[0];
                type = t.w[2];
            } else {
                return {};
            }
        }
        return offset;
    }

    Value computeLoad(const Ins& i) {
        const Ins& p = at(i.w[3]);
        if (p.op() != OpAccessChain) return {};
        const Ins& result = at(i.w[1]);
        if (result.op() == OpTypeImage || result.op() == OpTypeSampler || result.op() == OpTypeArray ||
            result.op() == OpTypeStruct || result.op() == OpTypeMatrix)
            return {};
        uint32_t storage = 0;
        const auto offset = byteOffset(p, storage);
        const bool push = storage == StoragePushConstant;
        if (!offset || (!push && storage != StorageUniform)) return {};
        const auto& from = push ? spec.push : spec.uniform;
        Value v(components(i.w[1]));
        for (size_t k = 0; k < v.size(); k++) {
            const auto it = from.find(*offset + 4 * static_cast<uint32_t>(k));
            if (it != from.end()) v[k] = it->second;
        }
        return v;
    }

    Value compute(uint32_t id) {
        const auto d = def.find(id);
        if (d == def.end()) return {};
        const Ins& i = *d->second;
        const auto& w = i.w;
        const uint16_t op = i.op();
        if (op == OpExtInstImport || resultOnly(op) || op == OpFunction || op == OpVariable) return {};
        const Ins& rt = at(w[1]);
        if (op == OpLoad) return is32scalar(rt) ? computeLoad(i) : Value{};
        if (!is32scalar(rt)) return {};
        const uint32_t n = components(w[1]);
        Value out(n);
        const auto unary = [&](auto f) {
            const Value a = eval(w[3]);
            for (uint32_t k = 0; k < n && k < a.size(); k++) if (a[k]) out[k] = f(*a[k]);
            return out;
        };
        const auto binary = [&](auto f) {
            const Value a = eval(w[3]), b = eval(w[4]);
            for (uint32_t k = 0; k < n && k < a.size() && k < b.size(); k++) if (a[k] && b[k]) out[k] = f(*a[k], *b[k]);
            return out;
        };
        using U = uint32_t;
        switch (op) {
        case OpConstant: return {w[3]};
        case OpConstantTrue: return {1u};
        case OpConstantFalse: return {0u};
        case OpConstantNull: return Value(n, 0u);
        case OpConstantComposite: case OpCompositeConstruct: {
            Value v;
            for (size_t k = 3; k < w.size(); k++) {
                Value p = eval(w[k]);
                if (p.empty()) p.resize(components(typeOf(w[k])));
                v.insert(v.end(), p.begin(), p.end());
            }
            return v;
        }
        case OpCompositeExtract: {
            const Value a = eval(w[3]);
            if (w.size() == 5 && w[4] < a.size()) return {a[w[4]]};
            return Value(n);
        }
        case OpVectorShuffle: {
            Value a = eval(w[3]);
            const Value b = eval(w[4]);
            a.resize(components(typeOf(w[3])));
            a.insert(a.end(), b.begin(), b.end());
            for (uint32_t k = 0; k < n; k++) if (w[5 + k] < a.size()) out[k] = a[w[5 + k]];
            return out;
        }
        case OpCopyObject: case OpBitcast: return unary([](U a) { return a; });
        case OpConvertUToF: return unary([](U a) { return asBits(static_cast<float>(a)); });
        case OpConvertSToF: return unary([](U a) { return asBits(static_cast<float>(static_cast<int32_t>(a))); });
        case OpConvertFToU: return unary([](U a) { return static_cast<U>(asFloat(a)); });
        case OpLogicalNot: return unary([](U a) -> U { return !a; });
        case OpIAdd: return binary([](U a, U b) { return a + b; });
        case OpISub: return binary([](U a, U b) { return a - b; });
        case OpIMul: return binary([](U a, U b) { return a * b; });
        case OpUDiv: return binary([](U a, U b) { return b ? a / b : 0u; });
        case OpUMod: return binary([](U a, U b) { return b ? a % b : 0u; });
        case OpShiftRightLogical: return binary([](U a, U b) { return b < 32 ? a >> b : 0u; });
        case OpShiftLeftLogical: return binary([](U a, U b) { return b < 32 ? a << b : 0u; });
        case OpBitwiseAnd: case OpLogicalAnd: return binary([](U a, U b) { return a & b; });
        case OpBitwiseOr: case OpLogicalOr: return binary([](U a, U b) { return a | b; });
        case OpIEqual: return binary([](U a, U b) -> U { return a == b; });
        case OpINotEqual: return binary([](U a, U b) -> U { return a != b; });
        case OpUGreaterThan: return binary([](U a, U b) -> U { return a > b; });
        case OpUGreaterThanEqual: return binary([](U a, U b) -> U { return a >= b; });
        case OpULessThan: return binary([](U a, U b) -> U { return a < b; });
        case OpULessThanEqual: return binary([](U a, U b) -> U { return a <= b; });
        case OpExtInst: {
            const uint32_t f = w[4];
            if (w[3] != glsl || w.size() != 7 || (f != 38 && f != 39 && f != 41 && f != 42)) return out;
            const Value a = eval(w[5]), b = eval(w[6]);
            for (uint32_t k = 0; k < n && k < a.size() && k < b.size(); k++) {
                if (!a[k] || !b[k]) continue;
                const int32_t x = static_cast<int32_t>(*a[k]), y = static_cast<int32_t>(*b[k]);
                out[k] = f == 38 ? std::min(*a[k], *b[k]) : f == 41 ? std::max(*a[k], *b[k])
                         : static_cast<U>(f == 39 ? std::min(x, y) : std::max(x, y));
            }
            return out;
        }
        case OpSelect: {
            const Value c = eval(w[3]), a = eval(w[4]), b = eval(w[5]);
            for (uint32_t k = 0; k < n; k++) {
                const size_t ck = c.size() == 1 ? 0 : k;
                if (ck >= c.size() || !c[ck]) continue;
                const Value& s = *c[ck] ? a : b;
                if (k < s.size()) out[k] = s[k];
            }
            return out;
        }
        case OpPhi: {
            bool first = true;
            for (size_t k = 3; k + 1 < w.size(); k += 2) {
                if (!reachable(w[k + 1]) || !edgeTaken(w[k + 1], labelOf[id])) continue;
                Value v = eval(w[k]);
                v.resize(n);
                if (first) out = v;
                else
                    for (uint32_t c = 0; c < n; c++)
                        if (out[c] != v[c]) out[c].reset();
                first = false;
            }
            return out;
        }
        default: return Value(n);
        }
    }

    bool is32scalar(const Ins& t) const {
        const Ins* s = &t;
        if (s->op() == OpTypeVector) s = &at(s->w[2]);
        return s->op() == OpTypeBool || ((s->op() == OpTypeInt || s->op() == OpTypeFloat) && s->w[2] == 32);
    }

    void dropDeadBlocks() {
        if (hasLoop) return;
        std::set<uint32_t> dead;
        for (const Ins& i : m.body)
            if (i.op() == OpLabel && !reachable(i.w[1])) dead.insert(i.w[1]);
        if (dead.empty()) return;
        std::vector<Ins> out;
        bool skip = false;
        for (const Ins& i : m.body) {
            if (i.op() == OpLabel) {
                skip = dead.count(i.w[1]) != 0;
                out.push_back(i);
                if (skip) out.push_back(make(OpUnreachable, {}));
                continue;
            }
            if (skip && i.op() != OpFunctionEnd) continue;
            if (i.op() == OpPhi) {
                std::vector<uint32_t> keep{i.w[1], i.w[2]};
                for (size_t k = 3; k + 1 < i.w.size(); k += 2)
                    if (!dead.count(i.w[k + 1])) keep.push_back(i.w[k]), keep.push_back(i.w[k + 1]);
                out.push_back(make(OpPhi, keep));
                continue;
            }
            out.push_back(i);
        }
        m.body = std::move(out);
    }

    std::pair<uint32_t, uint32_t> resolve(uint32_t pointer) {
        const Ins& p = at(pointer);
        uint32_t variable = pointer, element = 0;
        if (p.op() == OpAccessChain) {
            variable = p.w[3];
            if (p.w.size() != 5) fail("a resource in a nested array");
            const Value v = eval(p.w[4]);
            if (v.size() != 1 || !v[0]) fail("a resource array indexed by a value known on the GPU only");
            element = *v[0];
        } else if (p.op() != OpVariable) {
            fail("a resource reached in an unknown way");
        }
        const auto b = bindingOf.find(variable);
        if (b == bindingOf.end()) fail("a resource with no binding number");
        const Ins& target = at(at(at(variable).w[1]).w[3]);
        if (target.op() == OpTypeArray) {
            const Value n = eval(target.w[3]);
            if (n.size() == 1 && n[0] && element >= *n[0]) fail("a resource array read past its end");
        }
        return {b->second, element};
    }

    uint32_t layerOf(uint32_t coordinate) {
        const Value v = eval(coordinate);
        const uint32_t type = typeOf(coordinate);
        if (v.size() != 3 || !v[2]) fail("an array layer known on the GPU only");
        return at(at(type).w[2]).op() == OpTypeFloat ? static_cast<uint32_t>(asFloat(*v[2]) + 0.5f) : *v[2];
    }

    bool arrayed(const ImageRef& r) const { return at(r.type).w[5] != 0; }

    void collect() {
        for (const Ins& i : m.body) {
            const uint16_t op = i.op();
            if (op == OpLoad) {
                const uint16_t t = at(i.w[1]).op();
                if (t == OpTypeImage) {
                    const auto r = resolve(i.w[3]);
                    images[i.w[2]] = {r.first, r.second, i.w[1]};
                } else if (t == OpTypeSampler) {
                    samplers[i.w[2]] = resolve(i.w[3]).first;
                } else if (t == OpTypeSampledImage) {
                    fail("a combined image and sampler in the source");
                }
            } else if (op == OpSampledImage) {
                pairs[i.w[2]] = {i.w[3], i.w[4]};
            } else if ((op >= OpImageSampleImplicitLod && op <= 94) || op == OpImageGather) {
                const auto& p = pairs.at(i.w[3]);
                const ImageRef& r = images.at(p.first);
                const uint32_t layer = arrayed(r) ? layerOf(i.w[4]) : 0;
                samplerFor.emplace(std::make_tuple(r.binding, r.element, layer), samplers.at(p.second));
            }
        }
    }

    uint32_t findOrAdd(uint16_t op, const std::vector<uint32_t>& operands) {
        for (const auto* list : {&m.types, &added})
            for (const Ins& i : *list)
                if (i.op() == op && i.w.size() == operands.size() + 2 &&
                    std::equal(operands.begin(), operands.end(), i.w.begin() + 2))
                    return i.w[1];
        const uint32_t id = m.fresh();
        std::vector<uint32_t> w{id};
        w.insert(w.end(), operands.begin(), operands.end());
        added.push_back(make(op, w));
        return id;
    }

    uint32_t constant(uint32_t type, uint32_t bits) {
        for (const auto* list : {&m.types, &added})
            for (const Ins& i : *list) {
                if (i.w.size() >= 3 && i.w[1] == type) {
                    if (i.op() == OpConstant && i.w[3] == bits) return i.w[2];
                    if (i.op() == OpConstantTrue && bits && isBool(type)) return i.w[2];
                    if (i.op() == OpConstantFalse && !bits && isBool(type)) return i.w[2];
                }
            }
        const uint32_t id = m.fresh();
        if (isBool(type)) added.push_back(make(bits ? OpConstantTrue : OpConstantFalse, {type, id}));
        else added.push_back(make(OpConstant, {type, id, bits}));
        return id;
    }
    bool isBool(uint32_t type) const {
        const auto it = def.find(type);
        return it != def.end() && it->second->op() == OpTypeBool;
    }
    std::vector<Ins> added;
    std::vector<Ins> decorations;

    uint32_t floatType() { return findOrAdd(OpTypeFloat, {32}); }
    uint32_t vec(uint32_t scalar, uint32_t n) { return findOrAdd(OpTypeVector, {scalar, n}); }

    static constexpr uint32_t kR16f = 9, kR16 = 14;

    bool asFloatStore(const ImageRef& r) const {
        return at(r.type).w[7] == 2 && at(r.type).w[8] == kR16 && spec.floatStores.count(r.binding);
    }

    struct Bound {
        uint32_t variable, image, type;
    };

    Bound bind(const ImageRef& r, uint32_t layer, bool storage, uint32_t sampler) {
        const Ins& t = at(r.type);
        const uint32_t format = asFloatStore(r) ? kR16f : t.w[8];
        const uint32_t image =
            findOrAdd(OpTypeImage, {t.w[2], t.w[3], t.w[4], 0, t.w[6], t.w[7], format});
        const uint32_t type = storage ? image : findOrAdd(OpTypeSampledImage, {image});
        Resource key;
        key.use = storage ? Use::Write : Use::Read;
        key.binding = r.binding, key.element = r.element, key.layer = layer;
        key.sampler = storage ? kNone : sampler;
        key.format = format;
        const auto hit = variables.find(key);
        if (hit != variables.end()) return {hit->second, image, type};
        const uint32_t pointer = findOrAdd(OpTypePointer, {StorageUniformConstant, type});
        const uint32_t id = m.fresh();
        added.push_back(make(OpVariable, {pointer, id, StorageUniformConstant}));
        variables[key] = id;
        order.push_back(key);
        return {id, image, type};
    }

    uint32_t emit(std::vector<Ins>& out, uint16_t op, uint32_t type, std::vector<uint32_t> operands) {
        const uint32_t id = m.fresh();
        std::vector<uint32_t> w{type, id};
        w.insert(w.end(), operands.begin(), operands.end());
        out.push_back(make(op, w));
        return id;
    }

    uint32_t flatCoordinate(std::vector<Ins>& out, uint32_t coordinate) {
        const Ins& c = at(coordinate);
        const uint32_t scalar = at(c.w[1]).w[2];
        const uint32_t v2 = vec(scalar, 2);
        if (c.op() == OpCompositeConstruct && c.w.size() == 5) return c.w[3];
        if (c.op() == OpCompositeConstruct && c.w.size() == 6)
            return emit(out, OpCompositeConstruct, v2, {c.w[3], c.w[4]});
        return emit(out, OpVectorShuffle, v2, {coordinate, coordinate, 0, 1});
    }

    uint32_t glslImport() {
        if (glsl) return glsl;
        glsl = m.fresh();
        Ins i = make(OpExtInstImport, {glsl, 0x4c534c47u, 0x6474732eu, 0x3035342eu, 0u});
        size_t k = 0;
        while (k < m.head.size() && (m.head[k].op() == OpCapability || m.head[k].op() == 10)) k++;
        m.head.insert(m.head.begin() + static_cast<long>(k), i);
        return glsl;
    }

    void needQuery() {
        for (const Ins& i : m.head)
            if (i.op() == OpCapability && i.w[1] == CapabilityImageQuery) return;
        m.head.insert(m.head.begin(), make(OpCapability, {CapabilityImageQuery}));
    }

    void whiteOutside(std::vector<Ins>& out, Ins sample, uint32_t loaded, uint32_t imageType, uint32_t uv) {
        const uint32_t result = sample.w[2], resultType = sample.w[1];
        const uint32_t raw = m.fresh();
        sample.w[2] = raw;
        uint32_t offset = 0;
        if (sample.w.size() > 5) {
            const uint32_t mask = sample.w[5];
            size_t k = 6;
            if (mask & 1) k++;
            if (mask & 2) k++;
            if (mask & 4) k += 2;
            if (mask & 8) offset = sample.w[k];
        }
        out.push_back(sample);
        needQuery();
        const uint32_t ext = glslImport();
        const uint32_t f = floatType(), i32 = findOrAdd(OpTypeInt, {32, 1});
        const uint32_t f2 = vec(f, 2), i2 = vec(i32, 2);
        const uint32_t half = constant(f, asBits(0.5f)), zero = constant(f, 0), one = constant(f, asBits(1.0f));
        const uint32_t image = emit(out, OpImage, imageType, {loaded});
        const uint32_t whole = emit(out, OpImageQuerySizeLod, i2, {image, constant(i32, 0)});
        const uint32_t size = emit(out, OpConvertSToF, f2, {whole});
        uint32_t texel = emit(out, OpFMul, f2, {uv, size});
        if (offset) texel = emit(out, OpFAdd, f2, {texel, emit(out, OpConvertSToF, f2, {offset})});
        if (!spec.fineWeights) {
            const uint32_t steps = constant(f, asBits(256.0f)), back = constant(f, asBits(1.0f / 256.0f));
            const uint32_t scaled = emit(out, OpFAdd, f2, {emit(out, OpVectorTimesScalar, f2, {texel, steps}),
                                                           emit(out, OpCompositeConstruct, f2, {half, half})});
            texel = emit(out, OpVectorTimesScalar, f2, {emit(out, OpExtInst, f2, {ext, 8, scaled}), back});
        }
        const uint32_t halves = emit(out, OpCompositeConstruct, f2, {half, half});
        const uint32_t zeros = emit(out, OpCompositeConstruct, f2, {zero, zero});
        const uint32_t ones = emit(out, OpCompositeConstruct, f2, {one, one});
        const uint32_t low = emit(out, OpFAdd, f2, {texel, halves});
        const uint32_t high = emit(out, OpFAdd, f2, {emit(out, OpFSub, f2, {size, texel}), halves});
        const uint32_t near = emit(out, OpExtInst, f2, {ext, 37, low, high});
        const uint32_t inside = emit(out, OpExtInst, f2, {ext, 43, near, zeros, ones});
        const uint32_t cover = emit(out, OpFMul, f, {emit(out, OpCompositeExtract, f, {inside, 0}),
                                                     emit(out, OpCompositeExtract, f, {inside, 1})});
        const uint32_t rest = emit(out, OpFSub, f, {one, cover});
        const uint32_t white = emit(out, OpCompositeConstruct, resultType, {rest, rest, rest, rest});
        out.push_back(make(OpFAdd, {resultType, result, raw, white}));
    }

    uint32_t clampUnit(std::vector<Ins>& out, uint32_t value) {
        const uint32_t type = typeOf(value), n = components(type), f = n > 1 ? at(type).w[2] : type;
        uint32_t zero = constant(f, 0), one = constant(f, asBits(1.0f));
        const uint32_t ext = glslImport();
        if (n > 1) {
            zero = emit(out, OpCompositeConstruct, type, std::vector<uint32_t>(n, zero));
            one = emit(out, OpCompositeConstruct, type, std::vector<uint32_t>(n, one));
        }
        return emit(out, OpExtInst, type, {ext, 43, value, zero, one});
    }

    void lower() {
        std::vector<Ins> out;
        for (const Ins& i : m.body) {
            const uint16_t op = i.op();
            if ((op >= OpImageSampleImplicitLod && op <= 94) || op == OpImageGather) {
                const auto& p = pairs.at(i.w[3]);
                const ImageRef& r = images.at(p.first);
                const bool layered = arrayed(r);
                const uint32_t sampler = samplers.at(p.second);
                const Bound b = bind(r, layered ? layerOf(i.w[4]) : 0, false, sampler);
                Ins s = i;
                s.w[3] = emit(out, OpLoad, b.type, {b.variable});
                if (layered) s.w[4] = flatCoordinate(out, i.w[4]);
                if (spec.whiteBorder.count(sampler)) {
                    if (op != 88) fail("a white border on another kind of sample");
                    whiteOutside(out, s, s.w[3], b.image, s.w[4]);
                } else {
                    out.push_back(s);
                }
                continue;
            }
            if (op == OpImageWrite || op == OpImageRead || op == OpImageFetch) {
                const size_t k = op == OpImageWrite ? 1 : 3;
                const ImageRef& r = images.at(i.w[k]);
                const bool layered = arrayed(r), storage = at(r.type).w[7] == 2;
                if (op == OpImageRead) fail("a storage image that is read");
                const uint32_t layer = layered ? layerOf(i.w[k + 1]) : 0;
                Ins s = i;
                if (storage) {
                    const Bound b = bind(r, layer, true, kNone);
                    s.w[k] = emit(out, OpLoad, b.type, {b.variable});
                    if (asFloatStore(r)) s.w[3] = clampUnit(out, i.w[3]);
                } else {
                    const auto from = samplerFor.find(std::make_tuple(r.binding, r.element, layer));
                    const Bound b = bind(r, layer, false, from == samplerFor.end() ? kNone : from->second);
                    s.w[k] = emit(out, OpImage, b.image, {emit(out, OpLoad, b.type, {b.variable})});
                }
                if (layered) s.w[k + 1] = flatCoordinate(out, i.w[k + 1]);
                out.push_back(s);
                continue;
            }
            if (op == OpImageQuerySizeLod || op == OpImageQuerySize || op == OpImageQueryLevels) {
                const ImageRef& r = images.at(i.w[3]);
                const bool storage = at(r.type).w[7] == 2;
                uint32_t layer = 0, sampler = kNone;
                if (!storage)
                    for (const auto& [key, s] : samplerFor)
                        if (std::get<0>(key) == r.binding && std::get<1>(key) == r.element) {
                            layer = std::get<2>(key), sampler = s;
                            break;
                        }
                const Bound b = bind(r, layer, storage, sampler);
                Ins s = i;
                s.w[3] = emit(out, OpLoad, b.type, {b.variable});
                if (!storage) s.w[3] = emit(out, OpImage, b.image, {s.w[3]});
                if (arrayed(r) && op != OpImageQueryLevels) {
                    const uint32_t scalar = at(i.w[1]).w[2];
                    s.w[1] = vec(scalar, 2);
                    s.w[2] = m.fresh();
                    out.push_back(s);
                    guarded.insert(i.w[2]);
                    out.push_back(make(OpCompositeConstruct, {i.w[1], i.w[2], s.w[2], constant(scalar, 1)}));
                } else {
                    out.push_back(s);
                }
                continue;
            }
            out.push_back(i);
        }
        for (const Ins& i : out) {
            if (i.op() == OpCompositeExtract && guarded.count(i.w[3]) && i.w[4] == 2) fail("the number of an image's layers");
            if (i.op() == OpVectorShuffle && (guarded.count(i.w[3]) || guarded.count(i.w[4])))
                for (size_t k = 5; k < i.w.size(); k++)
                    if (i.w[k] % 3 == 2) fail("the number of an image's layers");
        }
        flush();
        m.body = std::move(out);
        index();
        findBlocks();
    }
    std::set<uint32_t> guarded;

    void flush() {
        m.types.insert(m.types.end(), added.begin(), added.end());
        added.clear();
    }

    void foldUses() {
        std::unordered_map<uint32_t, uint32_t> swap;
        std::vector<std::pair<uint32_t, uint32_t>> loads;
        for (const Ins& i : m.body) {
            const uint32_t id = resultOf(i);
            if (!id || i.op() == OpLabel || i.op() == OpFunction) continue;
            const uint32_t type = i.w[1];
            const uint16_t t = at(type).op();
            if (t != OpTypeInt && t != OpTypeFloat && t != OpTypeBool) {
                if (i.op() == OpLoad && t == OpTypeVector) loads.push_back({id, type});
                continue;
            }
            const Value v = eval(id);
            if (v.size() == 1 && v[0]) swap[id] = constant(type, *v[0]);
        }
        std::unordered_map<uint32_t, Value> partial;
        for (const auto& [id, type] : loads) {
            const Value v = eval(id);
            if (std::any_of(v.begin(), v.end(), [](const auto& c) { return c.has_value(); })) partial[id] = v;
        }
        std::vector<Ins> out;
        for (Ins i : m.body) {
            const Words w = idWords(i);
            for (size_t k = w.from; k < w.to; k++) {
                if (skipWord(i, k)) continue;
                const auto s = swap.find(i.w[k]);
                if (s != swap.end()) i.w[k] = s->second;
            }
            const uint32_t id = resultOf(i);
            const auto p = id ? partial.find(id) : partial.end();
            if (p == partial.end()) {
                out.push_back(i);
                continue;
            }
            const uint32_t type = i.w[1], scalar = at(type).w[2];
            uint32_t last = m.fresh();
            i.w[2] = last;
            out.push_back(i);
            size_t left = 0;
            for (const auto& c : p->second) left += c.has_value();
            for (uint32_t c = 0; c < p->second.size(); c++) {
                if (!p->second[c]) continue;
                const uint32_t to = --left ? m.fresh() : id;
                out.push_back(make(OpCompositeInsert, {type, to, constant(scalar, *p->second[c]), last, c}));
                last = to;
            }
        }
        flush();
        m.body = std::move(out);
        index();
        findBlocks();
    }

    static bool skipWord(const Ins& i, size_t k) {
        const uint16_t op = i.op();
        if (op == OpExtInst) return k == 4;
        if ((op >= OpImageSampleImplicitLod && op <= 94) || op == OpImageFetch) return k == 5;
        if (op == OpImageGather) return k == 6;
        if (op == OpImageWrite) return k == 4;
        if (op == OpFunction) return k == 2 || k == 3;
        return false;
    }

    void prune() {
        for (bool changed = true; changed;) {
            changed = false;
            index();
            std::set<uint32_t> used;
            const auto count = [&](const std::vector<Ins>& list) {
                for (const Ins& i : list) {
                    const Words w = idWords(i);
                    for (size_t k = w.from; k < w.to; k++)
                        if (!skipWord(i, k)) used.insert(i.w[k]);
                    if (!noResult(i.op()) && !resultOnly(i.op())) used.insert(i.w[1]);
                }
            };
            count(m.types), count(m.body);
            for (const Ins& i : m.head) {
                if (i.op() != OpEntryPoint) continue;
                used.insert(i.w[2]);
                size_t k = 3;
                while (k < i.w.size() && (i.w[k] >> 24) != 0) k++;
                for (k++; k < i.w.size(); k++) {
                    const auto v = def.find(i.w[k]);
                    if (v != def.end() && v->second->op() == OpVariable && v->second->w[3] == 1) used.insert(i.w[k]);
                }
            }
            const auto dead = [&](const Ins& i) {
                const uint32_t id = resultOf(i);
                if (!id || used.count(id) || i.op() == OpLabel || i.op() == OpFunction) return false;
                return !(i.op() >= OpAtomicFirst && i.op() <= OpAtomicLast);
            };
            for (auto* list : {&m.types, &m.body}) {
                const size_t before = list->size();
                list->erase(std::remove_if(list->begin(), list->end(), dead), list->end());
                changed |= list->size() != before;
            }
        }
        index();
    }

    Shader finish() {
        Shader s;
        const auto alive = [&](uint32_t id) { return def.count(id) != 0; };
        std::vector<std::pair<uint32_t, uint32_t>> numbers;
        uint32_t next = 0;
        for (const Ins& i : m.types) {
            if (i.op() != OpVariable) continue;
            if (i.w[3] == StoragePushConstant) fail("a push constant with no value given");
            if (i.w[3] != StorageUniform && i.w[3] != 12) continue;
            if (i.w[3] == 12 || isBuffer(i)) fail("a storage buffer");
            Resource r;
            r.use = Use::Block, r.binding = bindingOf.at(i.w[2]);
            if (!s.resources.empty()) fail("two uniform buffers");
            s.resources.push_back(r);
            numbers.push_back({i.w[2], next++});
        }
        for (const Use use : {Use::Read, Use::Write})
            for (const Resource& r : order) {
                const uint32_t id = variables.at(r);
                if (r.use != use || !alive(id)) continue;
                s.resources.push_back(r);
                numbers.push_back({id, next++});
            }
        for (const Ins& i : m.types)
            if (i.op() == OpVariable && i.w[3] == StorageUniformConstant &&
                std::none_of(numbers.begin(), numbers.end(), [&](const auto& n) { return n.first == i.w[2]; }))
                fail("a resource the rewrite does not know");

        const uint32_t version = m.header[1];
        s.words.assign(m.header, m.header + 5);
        const auto put = [&](const Ins& i) { s.words.insert(s.words.end(), i.w.begin(), i.w.end()); };
        for (Ins i : m.head) {
            if (i.op() == OpEntryPoint) {
                if (i.w[1] != 5) fail("not a compute shader");
                std::vector<uint32_t> w(i.w.begin() + 1, i.w.begin() + 3);
                w.push_back(0x6e69616du), w.push_back(0);
                size_t k = 3;
                while (k < i.w.size() && (i.w[k] >> 24) != 0) k++;
                for (k++; k < i.w.size(); k++)
                    if (alive(i.w[k]) && at(i.w[k]).w[3] != StorageUniformConstant) w.push_back(i.w[k]);
                if (version >= 0x10400)
                    for (const auto& n : numbers)
                        if (std::find(w.begin() + 2, w.end(), n.first) == w.end()) w.push_back(n.first);
                i = make(OpEntryPoint, w);
            }
            if (i.op() == OpExecutionMode && i.w[2] == 17) std::copy(i.w.begin() + 3, i.w.begin() + 6, s.local);
            put(i);
        }
        if (!s.local[0]) fail("no local size");
        for (const Ins& i : m.names) {
            if (!alive(i.w[1])) continue;
            if (i.op() == OpDecorate && (i.w[2] == DecBinding || i.w[2] == DecDescriptorSet)) continue;
            put(i);
        }
        for (const auto& n : numbers) {
            put(make(OpDecorate, {n.first, DecDescriptorSet, 0}));
            put(make(OpDecorate, {n.first, DecBinding, n.second}));
        }
        for (const Ins& i : m.types) put(i);
        for (const Ins& i : m.body) put(i);
        s.words[3] = m.header[3];
        return s;
    }

    bool isBuffer(const Ins& variable) const {
        const uint32_t target = at(variable.w[1]).w[3];
        for (const Ins& i : m.names)
            if (i.op() == OpDecorate && i.w[1] == target && i.w[2] == DecBufferBlock) return true;
        return false;
    }
};

}

Shader rewrite(const std::vector<uint32_t>& words, const Specialise& spec) {
    return Rewriter(words, spec).run();
}

}
