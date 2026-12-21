// SPDX-License-Identifier: GPL-3.0-or-later
#include "graph.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <tuple>

#include "pyramid_spv.h"

namespace lsfgconv {

namespace {

constexpr uint32_t kBlackSampler = 0, kClampSampler = 1;

uint32_t groups(uint32_t size, uint32_t tile) { return std::max(1u, (size + tile - 1) / tile); }

void put(std::vector<uint8_t>& block, size_t at, float v) { std::memcpy(block.data() + at, &v, 4); }

class Builder {
public:
    Builder(const std::map<uint32_t, Blob>& s, const Options& o) : shaders(s), options(o) {
        graph.frame = o.frame;
    }

    Graph graph;

    uint32_t image(const std::string& name, Size size, Format format, Role role = Role::Work, bool keep = false) {
        size.w = std::max(1u, size.w), size.h = std::max(1u, size.h);
        graph.images.push_back({size, format, role, name});
        kept.push_back(keep);
        return static_cast<uint32_t>(graph.images.size() - 1);
    }

    using Find = std::function<uint32_t(const Resource&)>;

    struct Call {
        uint32_t id;
        Specialise spec;
        uint32_t groupsX, groupsY;
        std::map<uint32_t, uint32_t> edges;
    };

    void pass(List& list, const Call& c, const Find& find) {
        Call call = c;
        call.spec.fineWeights = options.fineWeights;
        const Entry& e = entry(call);
        Pass p;
        p.shader = e.index;
        p.groupsX = c.groupsX, p.groupsY = c.groupsY;
        for (uint32_t n = 0; n < e.resources.size(); n++) {
            const Resource& r = e.resources[n];
            Bind b;
            b.binding = n, b.use = r.use;
            if (r.use != Use::Block) b.image = find(r);
            if (r.use == Use::Read && r.sampler != kNone) b.zeroEdge = c.edges.at(r.sampler) == kBlackSampler;
            p.binds.push_back(b);
        }
        list.passes.push_back(std::move(p));
    }

    void ownPass(List& list, const std::string& name, const std::vector<uint32_t>& words, uint32_t x, uint32_t y,
                 const std::vector<Bind>& binds) {
        Pass p;
        p.shader = shaderIndex(name, words);
        p.groupsX = x, p.groupsY = y, p.binds = binds;
        list.passes.push_back(std::move(p));
    }

    Graph finish() {
        if (options.share) share();
        dropUnused();
        return std::move(graph);
    }

private:
    struct Entry {
        uint32_t index;
        std::vector<Resource> resources;
    };
    using Key = std::tuple<uint32_t, std::map<uint32_t, uint32_t>, std::map<uint32_t, uint32_t>, std::set<uint32_t>>;

    const std::map<uint32_t, Blob>& shaders;
    const Options& options;
    std::vector<bool> kept;
    std::map<Key, Entry> entries;

    uint32_t shaderIndex(const std::string& name, const std::vector<uint32_t>& words) {
        for (uint32_t i = 0; i < graph.shaders.size(); i++)
            if (graph.shaders[i].words == words) return i;
        graph.shaders.push_back({name, words});
        return static_cast<uint32_t>(graph.shaders.size() - 1);
    }

    const Entry& entry(const Call& c) {
        const Key key{c.id, c.spec.push, c.spec.uniform, c.spec.whiteBorder};
        const auto hit = entries.find(key);
        if (hit != entries.end()) return hit->second;
        const auto blob = shaders.find(c.id);
        if (blob == shaders.end() || !blob->second.spirv())
            throw Error("this file has no SPIR-V shader " + std::to_string(c.id));
        Shader s;
        try {
            s = rewrite(blob->second.words(), c.spec);
        } catch (const Error& e) {
            throw Error("shader " + std::to_string(c.id) + ": " + e.what());
        }
        std::string name = std::to_string(c.id);
        for (const auto& g : graph.shaders)
            if (g.name.rfind(name, 0) == 0) name += "'";
        Entry e{shaderIndex(name, s.words), s.resources};
        return entries.emplace(key, std::move(e)).first->second;
    }

    void share() {
        const size_t n = graph.images.size();
        std::vector<int> first(n, -1), last(n, -1);
        std::vector<bool> fixed = kept;
        int at = 0;
        std::vector<int> writtenIn(n, -1);
        for (int added = 0; added < 2; added++) {
            const auto l = std::find_if(graph.lists.begin(), graph.lists.end(),
                                        [&](const List& x) { return x.state == 0 && x.added == (added != 0); });
            for (const Pass& p : l->passes) {
                for (const Bind& b : p.binds) {
                    if (b.use == Use::Block) continue;
                    if (b.use == Use::Read && first[b.image] < 0) fixed[b.image] = true;
                    if (b.use == Use::Read && added && writtenIn[b.image] == 0) fixed[b.image] = true;
                }
                for (const Bind& b : p.binds) {
                    if (b.use == Use::Block) continue;
                    if (first[b.image] < 0) first[b.image] = at;
                    if (b.use == Use::Write) {
                        if (writtenIn[b.image] >= 0 && writtenIn[b.image] != added) fixed[b.image] = true;
                        writtenIn[b.image] = added;
                    }
                    last[b.image] = at;
                }
                at++;
            }
        }
        std::vector<uint32_t> to(n);
        for (uint32_t i = 0; i < n; i++) to[i] = i;
        std::vector<uint32_t> byStart;
        for (uint32_t i = 0; i < n; i++)
            if (first[i] >= 0 && !fixed[i] && graph.images[i].role == Role::Work) byStart.push_back(i);
        std::stable_sort(byStart.begin(), byStart.end(), [&](uint32_t a, uint32_t b) { return first[a] < first[b]; });
        std::vector<std::pair<uint32_t, int>> slots;
        for (const uint32_t i : byStart) {
            const Image& im = graph.images[i];
            bool found = false;
            for (auto& [slot, busy] : slots) {
                const Image& s = graph.images[slot];
                if (busy >= first[i] || s.size.w != im.size.w || s.size.h != im.size.h || s.format != im.format) continue;
                to[i] = slot, busy = last[i], found = true;
                break;
            }
            if (!found) slots.push_back({i, last[i]});
        }
        for (List& l : graph.lists)
            for (Pass& p : l.passes)
                for (Bind& b : p.binds)
                    if (b.use != Use::Block) b.image = to[b.image];
    }

    void dropUnused() {
        std::vector<bool> used(graph.images.size());
        for (const List& l : graph.lists)
            for (const Pass& p : l.passes)
                for (const Bind& b : p.binds)
                    if (b.use != Use::Block) used[b.image] = true;
        std::vector<uint32_t> to(used.size());
        std::vector<Image> keep;
        for (size_t i = 0; i < used.size(); i++)
            if (used[i]) to[i] = static_cast<uint32_t>(keep.size()), keep.push_back(graph.images[i]);
        for (List& l : graph.lists)
            for (Pass& p : l.passes)
                for (Bind& b : p.binds)
                    if (b.use != Use::Block) b.image = to[b.image];
        graph.images = std::move(keep);
    }
};

Size flowSize(const Options& o) {
    return {std::max(1u, static_cast<uint32_t>(static_cast<float>(o.frame.w) * o.flow)),
            std::max(1u, static_cast<uint32_t>(static_cast<float>(o.frame.h) * o.flow))};
}

Size halfUp(Size s) { return {(s.w + 1) / 2, (s.h + 1) / 2}; }

using Ids = std::vector<uint32_t>;

Ids join(std::initializer_list<Ids> parts) {
    Ids out;
    for (const Ids& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

class Lsfg31 {
public:
    Lsfg31(const std::map<uint32_t, Blob>& shaders, const Options& o)
        : b(shaders, o), options(o), base(o.half ? 49 : 98), wide(o.model == Model::Lsfg31 ? 2 : 1),
          packed(!shaders.count(353) && shaders.count(kNamed)) {}

    Graph build() {
        b.graph.states = 3;
        b.graph.block.assign(48, 0);
        put(b.graph.block, packed ? 16 : 24, 1.0f / options.flow);
        put(b.graph.block, packed ? 0 : 28, 0.5f);
        put(b.graph.block, packed ? 20 : 32, 0.5f);
        b.graph.phaseAt = packed ? 0 : 28;
        images();
        for (uint32_t state = 0; state < 3; state++) {
            List real, added;
            real.state = added.state = state;
            added.added = true;
            const uint32_t now = current = (3 - state) % 3;
            shared(real, now);
            generation(added, now);
            b.graph.lists.push_back(std::move(real));
            b.graph.lists.push_back(std::move(added));
        }
        return b.finish();
    }

private:
    static constexpr uint32_t kLevels = 7, kMotionLevels = 6, kFirstDetail = 4;
    enum Border { Black, White };
    Builder b;
    const Options& options;
    const uint32_t base, wide;
    const bool packed;
    uint32_t current = 0;
    uint32_t newer = 0, older = 0, out = 0, nothing = 0;
    std::array<uint32_t, kLevels> mip{};
    std::array<Size, kLevels> quarter{}, half{};
    std::array<Ids, kLevels> alphaA, alphaB, alphaC;
    std::array<std::array<Ids, 3>, kLevels> feature;
    Ids betaA, betaB, motion;
    struct Net {
        Ids a, b;
        uint32_t out = 0;
    };
    std::array<Net, kLevels> gamma, detail;
    std::array<uint32_t, kLevels> detailOut{};

    Ids group(const std::string& name, uint32_t count, Size size, Format format = Format::Rgba8, bool keep = false) {
        Ids ids;
        for (uint32_t i = 0; i < count; i++)
            ids.push_back(b.image(name + "." + std::to_string(i), size, format, Role::Work, keep));
        return ids;
    }

    void images() {
        newer = b.image("newer", options.frame, Format::Rgba8, Role::Newer);
        older = b.image("older", options.frame, Format::Rgba8, Role::Older);
        out = b.image("added", options.frame, Format::Rgba8, Role::Added);
        nothing = b.image("nothing", {1, 1}, Format::Rgba16f, Role::Work, true);
        const Size flow = flowSize(options);
        for (uint32_t l = 0; l < kLevels; l++) {
            const std::string n = std::to_string(l);
            const Size s{std::max(1u, flow.w >> l), std::max(1u, flow.h >> l)};
            half[l] = halfUp(s), quarter[l] = halfUp(half[l]);
            mip[l] = b.image("mip" + n, s, Format::R8);
            alphaA[l] = group("alphaA" + n, wide, half[l]);
            alphaB[l] = group("alphaB" + n, wide, half[l]);
            alphaC[l] = group("alphaC" + n, 2 * wide, quarter[l]);
            for (uint32_t h = 0; h < 3; h++)
                feature[l][h] = group("feature" + n + "." + std::to_string(h), 2 * wide, quarter[l], Format::Rgba8, true);
        }
        betaA = group("betaA", 2, quarter[0]);
        betaB = group("betaB", 2, quarter[0]);
        for (uint32_t i = 0; i < kMotionLevels; i++)
            motion.push_back(b.image("motion" + std::to_string(i), {quarter[0].w >> i, quarter[0].h >> i}, Format::R8));
        for (uint32_t i = 0; i < kLevels; i++) {
            const uint32_t l = kLevels - 1 - i;
            const std::string n = std::to_string(i);
            gamma[i] = {group("gammaA" + n, 2 + wide, quarter[l]), group("gammaB" + n, 2 * wide, quarter[l]),
                        b.image("flow" + n, quarter[l], Format::Rgba16f)};
            if (i < kFirstDetail) continue;
            detail[i] = {group("detailA" + n, 2 + wide, quarter[l]), group("detailB" + n, 2 * wide, quarter[l]),
                         b.image("detail" + n, quarter[l], Format::Rgba16f)};
            detailOut[i] = b.image("extra" + n, quarter[l], Format::Rgba16f);
        }
    }

    uint32_t packedId(uint32_t id, bool inDetail) const {
        if (id == 255) return kNamed;
        if (id == 256) return 1;
        const uint32_t at = id == 280 ? (inDetail ? 8 : 3)
                            : id == 281 ? 17
                            : id <= 285 ? id - 278
                            : id <= 289 ? id - 277
                            : id <= 293 ? id - 277
                            : id <= 297 ? id - 276
                                        : id - 276;
        return at + (wide == 1 ? 24 : 0) + (options.half ? 48 : 0);
    }

    uint32_t packedImage(const Resource& r) const {
        const uint32_t slot = r.use == Use::Read ? r.binding - 1 : r.binding, e = r.element, l = r.layer;
        const uint32_t deep = e + kFirstDetail;
        if (r.binding == 4) return l == 0 ? newer : older;
        if (r.binding == 55) return out;
        switch (slot) {
        case 5: return mip.at(e);
        case 7: return alphaA.at(kLevels - 1 - e).at(l);
        case 9: return alphaB.at(kLevels - 1 - e).at(l);
        case 11: return alphaC.at(kLevels - 1 - e).at(l);
        case 13: return feature.at(kLevels - 1 - e).at((l / (2 * wide) + current) % 3).at(l % (2 * wide));
        case 15: case 19: return betaA.at(l);
        case 17: case 21: return betaB.at(l);
        case 23: return motion.at(e);
        case 25: case 29: return gamma.at(e).a.at(l);
        case 27: case 31: return gamma.at(e).b.at(l);
        case 33: return gamma.at(e).out;
        case 35: case 39: case 47: case 51: return detail.at(deep).a.at(l);
        case 37: case 41: case 45: case 49: return detail.at(deep).b.at(l);
        case 43: return detail.at(deep).out;
        case 53: return detailOut.at(deep);
        default: throw Error("LSFG 3.1: an image the graph does not know");
        }
    }

    void runPacked(List& list, uint32_t id, Size size, uint32_t tile, Border border, uint32_t first,
                   uint32_t firstDetail) {
        Builder::Call c;
        c.id = packedId(id, step.inDetail);
        for (const uint32_t at : {4u, 8u, 12u}) c.spec.uniform[at] = 0;
        c.spec.push = {{0, first | firstDetail}, {4, step.at}};
        c.groupsX = groups(size.w, tile), c.groupsY = groups(size.h, tile);
        c.edges = {{1, kBlackSampler}, {2, kBlackSampler}, {3, kClampSampler}};
        if (border == White) c.spec.whiteBorder.insert(2);
        b.pass(list, c, [&](const Resource& r) { return packedImage(r); });
    }

    struct Step {
        uint32_t at = 0;
        bool inDetail = false;
    } step;

    void run(List& list, uint32_t id, Size size, uint32_t tile, const Ids& reads, const Ids& writes,
             Border border = Black, uint32_t first = 0, uint32_t firstDetail = 0) {
        if (packed) return runPacked(list, id, size, tile, border, first, firstDetail);
        Builder::Call c;
        c.id = id + base - (id >= 280 && wide == 2 ? 23 : 0);
        for (const uint32_t at : {0u, 4u, 16u, 20u}) c.spec.uniform[at] = 0;
        c.spec.uniform[8] = first, c.spec.uniform[12] = firstDetail;
        c.groupsX = groups(size.w, tile), c.groupsY = groups(size.h, tile);
        c.edges = {{16, kBlackSampler}, {17, kClampSampler}};
        if (border == White) c.spec.whiteBorder.insert(16);
        b.pass(list, c, [&](const Resource& r) {
            const Ids& from = r.use == Use::Read ? reads : writes;
            const uint32_t at = r.binding - (r.use == Use::Read ? 32 : 48);
            if (at >= from.size()) throw Error("shader " + std::to_string(c.id) + ": an image the graph does not have");
            return from[at];
        });
    }

    void shared(List& list, uint32_t now) {
        run(list, 255, flowSize(options), 64, {newer}, Ids(mip.begin(), mip.end()));
        for (uint32_t l = 0; l < kLevels; l++) step = {kLevels - 1 - l, false}, run(list, 290, half[l], 8, {mip[l]}, alphaA[l]);
        for (uint32_t l = 0; l < kLevels; l++) step = {kLevels - 1 - l, false}, run(list, 291, half[l], 8, alphaA[l], alphaB[l]);
        for (uint32_t l = 0; l < kLevels; l++) step = {kLevels - 1 - l, false}, run(list, 292, quarter[l], 8, alphaB[l], alphaC[l]);
        for (uint32_t l = 0; l < kLevels; l++) step = {kLevels - 1 - l, false}, run(list, 293, quarter[l], 8, alphaC[l], feature[l][now]);
        const auto& f = feature[0];
        run(list, 298, quarter[0], 8, join({f[(now + 1) % 3], f[(now + 2) % 3], f[now]}), betaA, White);
        run(list, 299, quarter[0], 8, betaA, betaB);
        run(list, 300, quarter[0], 8, betaB, betaA);
        run(list, 301, quarter[0], 8, betaA, betaB);
        run(list, 302, quarter[0], 32, betaB, motion);
    }

    void gammaStep(List& list, uint32_t i, uint32_t step, const Ids& frames, uint32_t before, uint32_t flow) {
        this->step = {i, false};
        const Size s = quarter[kLevels - 1 - i];
        const Net& g = gamma[i];
        const uint32_t first = i == 0;
        const Ids most(g.a.begin(), g.a.begin() + 2 * wide), start(g.a.begin(), g.a.begin() + 3);
        if (step == 0) run(list, 280, s, 8, join({frames, {before}}), start, White, first);
        if (step == 1) run(list, 282, s, 8, start, g.b);
        if (step == 2) run(list, 283, s, 8, g.b, most);
        if (step == 3) run(list, 284, s, 8, most, g.b);
        if (step == 4) run(list, 285, s, 8, join({g.b, {before, flow}}), {g.out}, Black, first);
    }

    void detailStep(List& list, uint32_t i, uint32_t step, const Ids& frames, uint32_t before, uint32_t flow) {
        this->step = {i - kFirstDetail, true};
        const Size s = quarter[kLevels - 1 - i];
        const Net& d = detail[i];
        const uint32_t first = i == kFirstDetail;
        const Ids most(d.a.begin(), d.a.begin() + 2 * wide), start(d.a.begin(), d.a.begin() + 3);
        const Ids thinA(d.a.begin(), d.a.begin() + wide), thinB(d.b.begin(), d.b.begin() + wide);
        const bool old = options.oldWiring;
        const uint32_t prior = first ? nothing : old ? before : detail[i - 1].out;
        const uint32_t priorFlow = first && old ? nothing : before;
        const uint32_t firstA = old ? 0 : first, firstB = old ? first : 0;
        const uint32_t priorDetail = first ? nothing : detail[i - 1].out;
        const uint32_t priorExtra = first ? nothing : detailOut[i - 1];
        if (step == 0) run(list, 280, s, 8, join({frames, {prior}}), start, White, firstA, firstB);
        if (step == 1) run(list, 286, s, 8, start, d.b);
        if (step == 2) run(list, 287, s, 8, d.b, most);
        if (step == 3) run(list, 288, s, 8, most, d.b);
        if (step == 4) run(list, 289, s, 8, join({d.b, {prior, flow}}), {d.out}, Black, firstA, firstB);
        if (step == 5) run(list, 281, s, 8, join({frames, {priorFlow, priorDetail}}), thinB, White, 0, first);
        if (step == 6) run(list, 294, s, 8, thinB, thinA);
        if (step == 7) run(list, 295, s, 8, thinA, thinB);
        if (step == 8) run(list, 296, s, 8, thinB, thinA);
        if (step == 9) run(list, 297, s, 8, join({thinA, {priorExtra}}), {detailOut[i]}, Black, 0, first);
    }

    void generation(List& list, uint32_t now) {
        for (uint32_t i = 0; i < kLevels; i++) {
            const uint32_t l = kLevels - 1 - i;
            const Ids frames = join({feature[l][(now + 2) % 3], feature[l][now]});
            const uint32_t before = i == 0 ? nothing : gamma[i - 1].out;
            const uint32_t flow = motion[std::min(l, kMotionLevels - 1)];
            const bool more = i >= kFirstDetail;
            for (uint32_t step = 0; step < (more ? 10u : 5u); step++) {
                if (step < 5) gammaStep(list, i, step, frames, before, flow);
                if (more) detailStep(list, i, step, frames, before, flow);
            }
        }
        run(list, 256, options.frame, 16,
            {older, newer, gamma[kLevels - 1].out, detail[kLevels - 1].out, detailOut[kLevels - 1]}, {out});
    }
};

class Lsfg4 {
public:
    Lsfg4(const std::map<uint32_t, Blob>& shaders, const Options& o)
        : b(shaders, o), options(o), base(o.half ? 30 : 0), flow(flowSize(o)) {
        levels = 3;
        while (levels < kSteps && std::min(flow.w, flow.h) > (1u << (levels + 2))) levels++;
        if (options.model == Model::Lsfg4Fast && levels > 3) levels--;
    }

    Graph build() {
        b.graph.states = 2;
        b.graph.block.assign(32, 0);
        put(b.graph.block, 0, 0.5f);
        put(b.graph.block, 16, 1.0f / options.flow);
        put(b.graph.block, 20, 0.5f);
        b.graph.phaseAt = 0;
        newer = b.image("newer", options.frame, Format::Rgba8, Role::Newer);
        older = b.image("older", options.frame, Format::Rgba8, Role::Older);
        out = b.image("added", options.frame, Format::Rgba8, Role::Added);
        nothing = b.image("nothing", {1, 1}, Format::Rgba8, Role::Work, true);
        for (uint32_t l = 0; l < std::max(levels, 7u); l++)
            pyramid.push_back(b.image("pyramid" + std::to_string(l), ceilSize(l), Format::Rgba8));
        for (uint32_t state = 0; state < 2; state++) {
            List real, added;
            real.state = added.state = state;
            added.added = true;
            now = state;
            shared(real);
            run(added, 103, options.frame, 16, 16, 0, 0);
            b.graph.lists.push_back(std::move(real));
            b.graph.lists.push_back(std::move(added));
        }
        return b.finish();
    }

private:
    static constexpr uint32_t kSteps = 10, kFineLevels = 3;
    Builder b;
    const Options& options;
    const uint32_t base;
    const Size flow;
    uint32_t levels = 0, now = 0;
    uint32_t newer = 0, older = 0, out = 0, nothing = 0;
    Ids pyramid;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, uint32_t> made;

    Size ceilSize(uint32_t shift) const {
        const auto down = [&](uint32_t v) { return std::max(1u, (v + (1u << shift) - 1) >> shift); };
        return {down(flow.w), down(flow.h)};
    }

    uint32_t depth(uint32_t slot, uint32_t element) const {
        const uint32_t step = kSteps - 1 - element, fine = kFineLevels - 1 - element;
        switch (slot) {
        case 7: case 9: case 11: return element + 1;
        case 13: case 15: case 17: return element + 2;
        case 19: return 1;
        case 21: case 23: case 25: return 2;
        case 27: case 29: return 1;
        case 31: case 41: case 43: case 59: case 67: case 69: return step + 2;
        case 33: case 35: case 37: case 39: case 61: case 63: case 65: return step + 3;
        case 83: case 91: case 93: return fine + 2;
        case 85: case 87: case 89: return fine + 3;
        case 107: return 2;
        default: throw Error("LSFG 4: an image the graph does not know");
        }
    }

    static Format formatOf(uint32_t slot) {
        switch (slot) {
        case 43: case 93: return Format::Rg16f;
        case 69: case 107: case 29: return Format::R16f;
        case 27: return Format::R8;
        default: return Format::Rgba8;
        }
    }

    uint32_t get(uint32_t slot, uint32_t direction, uint32_t element, uint32_t layer) {
        const bool history = slot == 17 || (slot == 11 && element == 0);
        const uint32_t bank = slot == 17 ? 4 : 2;
        if (history) layer = (layer / bank ^ now) * bank + layer % bank;
        const auto key = std::make_tuple(slot * 2 + direction, element, layer);
        const auto hit = made.find(key);
        if (hit != made.end()) return hit->second;
        const std::string name = "s" + std::to_string(slot) + (direction ? "b" : "f") + std::to_string(element) + "." +
                                 std::to_string(layer);
        return made[key] = b.image(name, ceilSize(depth(slot, element)), formatOf(slot), Role::Work, history || slot == 29);
    }

    uint32_t find(uint32_t id, uint32_t direction, const Resource& r) {
        const bool read = r.use == Use::Read;
        const uint32_t n = r.binding;
        if (id == 103) {
            if (n == 4) return r.layer == 0 ? newer : older;
            if (n == 109) return out;
        }
        if (n == 6) return pyramid.at(r.element);
        if (id == 101 && !read) return r.element + 7 < pyramid.size() ? pyramid[7 + r.element] : spare(7 + r.element);
        if (id == 104 && n == 8) return pyramid.at(7 + r.element);
        if (id == 127 && n == 58) return get(69, direction, r.element, r.layer);
        const uint32_t slot = read ? n - 1 : n;
        const bool inFlow = id >= 115 && id <= 133;
        if (inFlow && slot != 17) {
            return get(slot, direction, r.element, r.layer);
        }
        if (slot == 57) return get(43, 1, r.element, r.layer);
        if (slot == 81) return get(69, 1, r.element, r.layer);
        if (slot == 105) return get(93, 1, r.element, r.layer);
        return get(slot, 0, r.element, r.layer);
    }

    uint32_t spare(uint32_t level) {
        const auto key = std::make_tuple(100000u, level, 0u);
        const auto hit = made.find(key);
        if (hit != made.end()) return hit->second;
        return made[key] = b.image("spare" + std::to_string(level), ceilSize(level), Format::Rgba8);
    }

    void run(List& list, uint32_t id, Size size, uint32_t tileX, uint32_t tileY, uint32_t step, uint32_t direction,
             bool first = false) {
        Builder::Call c;
        c.id = id + (id >= 104 ? base : 0);
        for (const uint32_t at : {4u, 8u, 12u}) c.spec.uniform[at] = 0;
        c.spec.push = {{0, first}, {4, step}, {8, direction}};
        c.spec.floatStores = {69, 107};
        c.groupsX = groups(size.w, tileX), c.groupsY = groups(size.h, tileY);
        c.edges = {{1, kBlackSampler}, {3, kClampSampler}};
        b.pass(list, c, [&](const Resource& r) { return find(id, direction, r); });
    }

    void shared(List& list) {
        std::vector<Bind> binds{{0, Use::Block, false, 0}, {1, Use::Read, false, newer}};
        for (uint32_t l = 0; l < 7; l++) binds.push_back({2 + l, Use::Write, false, pyramid[l]});
        const std::vector<uint32_t> words(kPyramidSpv, kPyramidSpv + sizeof kPyramidSpv / 4);
        b.ownPass(list, "pyramid", words, groups(flow.w, 64), groups(flow.h, 64), binds);
        if (levels > 7) run(list, 101, ceilSize(6), 8, 8, 0, 0);
        for (uint32_t l = levels; l-- > 0;) {
            run(list, 104, ceilSize(l + 1), 8, 8, l, 0);
            run(list, 105, ceilSize(l + 1), 8, 8, l, 0);
            run(list, 106, ceilSize(l + 1), 8, 8, l, 0);
            run(list, 107, ceilSize(l + 2), 8, 8, l, 0);
            run(list, 108, ceilSize(l + 2), 8, 8, l, 0);
            run(list, 109, ceilSize(l + 2), 8, 8, l, 0);
        }
        run(list, 110, ceilSize(1), 8, 8, 0, 0);
        run(list, 111, ceilSize(2), 8, 8, 0, 0);
        run(list, 112, ceilSize(2), 8, 8, 0, 0);
        run(list, 113, ceilSize(2), 8, 8, 0, 0);
        run(list, 114, ceilSize(1), 8, 8, 0, 0);
        for (uint32_t l = levels; l-- > 0;) {
            const Size fine = ceilSize(l + 2), coarse = ceilSize(l + 3);
            const uint32_t step = kSteps - 1 - l;
            const bool first = l + 1 == levels;
            for (uint32_t d = 0; d < 2; d++) {
                run(list, 115, fine, 8, 4, step, d, first);
                for (const uint32_t id : {116u, 117u, 118u, 119u}) run(list, id, coarse, 8, 4, step, d, first);
                run(list, 120, fine, 8, 4, step, d, first);
                run(list, 121, fine, 8, 4, step, d, first);
            }
            if (l < kFineLevels)
                for (uint32_t d = 0; d < 2; d++) {
                    const uint32_t at = kFineLevels - 1 - l;
                    run(list, 128, fine, 8, 4, at, d, at == 0);
                    for (const uint32_t id : {129u, 130u, 131u}) run(list, id, coarse, 8, 4, at, d, at == 0);
                    run(list, 132, fine, 8, 4, at, d, at == 0);
                    run(list, 133, fine, 8, 4, at, d, at == 0);
                }
            for (uint32_t d = 0; d < 2; d++) {
                run(list, 122, fine, 8, 4, step, d, first);
                for (const uint32_t id : {123u, 124u, 125u}) run(list, id, coarse, 8, 4, step, d, first);
                run(list, 126, fine, 8, 4, step, d, first);
                run(list, 127, fine, 8, 4, step, d, first);
            }
        }
        run(list, 102, ceilSize(2), 16, 16, 0, 0);
    }
};

}

Graph buildGraph(const std::map<uint32_t, Blob>& shaders, const Options& options) {
    if (options.frame.w < 128 || options.frame.h < 128 || options.frame.w > 16384 || options.frame.h > 16384)
        throw Error("a frame size out of range");
    if (!(options.flow >= 0.2f && options.flow <= 1.0f)) throw Error("a flow scale out of range");
    if (options.model == Model::Lsfg4 || options.model == Model::Lsfg4Fast) return Lsfg4(shaders, options).build();
    return Lsfg31(shaders, options).build();
}

std::string describe(const Graph& g) {
    static const char* const formats[] = {"rgba8", "r8", "rgba16f", "rg16f", "r16f"};
    static const char* const roles[] = {"work", "newer", "added", "older", "scratch"};
    std::string s = "ngpack 1\nframe " + std::to_string(g.frame.w) + " " + std::to_string(g.frame.h) + "\nstates " +
                    std::to_string(g.states) + "\nblock ";
    char hex[3];
    for (const uint8_t b : g.block) std::snprintf(hex, sizeof hex, "%02x", b), s += hex;
    s += " phase " + std::to_string(g.phaseAt) + "\n";
    for (const Image& i : g.images)
        s += "image " + i.name + " " + formats[static_cast<int>(i.format)] + " " + std::to_string(i.size.w) + " " +
             std::to_string(i.size.h) + " " + roles[static_cast<int>(i.role)] + "\n";
    for (size_t i = 0; i < g.shaders.size(); i++)
        s += "shader s" + g.shaders[i].name + " " + std::to_string(i) + ".ngs\n";
    for (const List& l : g.lists) {
        s += std::string("list ") + (l.added ? "added " : "real ") + std::to_string(l.state) + "\n";
        for (const Pass& p : l.passes) {
            s += "pass s" + g.shaders[p.shader].name + " " + std::to_string(p.groupsX) + " " + std::to_string(p.groupsY) + "\n";
            for (const Bind& b : p.binds) {
                s += "bind " + std::to_string(b.binding);
                if (b.use == Use::Block) s += " block\n";
                else if (b.use == Use::Write) s += " write " + g.images[b.image].name + "\n";
                else s += " read " + g.images[b.image].name + (b.zeroEdge ? " zero linear\n" : " clamp linear\n");
            }
        }
    }
    return s + "end\n";
}

}
