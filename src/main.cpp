// SPDX-License-Identifier: GPL-3.0-or-later
#include <sys/stat.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

#include "compile.h"

using namespace lsfgconv;

namespace {

void save(const std::string& path, const void* data, size_t size) {
    std::ofstream f(path, std::ios::binary);
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!f) throw Error("cannot write " + path);
}

double seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int usage() {
    std::fprintf(stderr,
                 "usage: lsfg-convert <your .dll> <width> <height> <out.ngp> [--model 3.1|3.1-fast|4|4-fast]\n"
                 "       [--flow <percent>] [--fp16] [--no-share] [--old-wiring] [--fine-weights] [--keep <folder>] [--graph-only] [--costs]\n");
    return 2;
}

}

int main(int argc, char** argv) {
    if (argc < 5) return usage();
    umask(077);
    Options o;
    o.frame = {static_cast<uint32_t>(std::atoi(argv[2])), static_cast<uint32_t>(std::atoi(argv[3]))};
    std::string keep;
    bool only = false, costs = false;
    for (int i = 5; i < argc; i++) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string { return ++i < argc ? argv[i] : ""; };
        if (a == "--model") {
            const std::string m = next();
            if (m == "3.1") o.model = Model::Lsfg31;
            else if (m == "3.1-fast") o.model = Model::Lsfg31Fast;
            else if (m == "4") o.model = Model::Lsfg4;
            else if (m == "4-fast") o.model = Model::Lsfg4Fast;
            else return usage();
        } else if (a == "--flow") o.flow = static_cast<float>(std::atof(next().c_str()) / 100.0);
        else if (a == "--fp16") o.half = true;
        else if (a == "--no-share") o.share = false;
        else if (a == "--old-wiring") o.oldWiring = true;
        else if (a == "--fine-weights") o.fineWeights = true;
        else if (a == "--keep") keep = next();
        else if (a == "--graph-only") only = true;
        else if (a == "--costs") costs = true;
        else return usage();
    }
    try {
        std::ifstream f(argv[1], std::ios::binary);
        const std::vector<char> dll((std::istreambuf_iterator<char>(f)), {});
        if (dll.empty()) throw Error("cannot read the file");
        const double start = seconds();
        const auto shaders = readShaders(reinterpret_cast<const uint8_t*>(dll.data()), dll.size());
        Graph g = buildGraph(shaders, o);
        const double built = seconds();
        size_t passes[2] = {g.lists[0].passes.size(), g.lists[1].passes.size()};
        std::printf("graph: %zu shaders, %zu images, %zu passes a frame and %zu for each added frame, %.2f s\n",
                    g.shaders.size(), g.images.size(), passes[0], passes[1], built - start);
        const auto keepGraph = [&] {
            if (keep.empty()) return;
                mkdir(keep.c_str(), 0700);
                const std::string text = describe(g);
                save(keep + "/graph.txt", text.data(), text.size());
                for (size_t i = 0; i < g.shaders.size(); i++)
                    save(keep + "/" + std::to_string(i) + ".spv", g.shaders[i].words.data(), g.shaders[i].words.size() * 4);
        };
        if (only) {
            keepGraph();
            return 0;
        }
        std::vector<Compiled> compiled;
        {
            const Compiler c;
            for (const GraphShader& s : g.shaders) {
                compiled.push_back(c.compile(s.words));
                const Compiled& r = compiled.back();
                if (!r.refused.empty()) throw Error("shader " + s.name + " refused: " + r.refused);
            }
        }
        mergeShaders(g, compiled);
        keepGraph();
        for (size_t i = 0; i < compiled.size(); i++) {
            const Compiled& r = compiled[i];
            if (costs)
                std::printf("shader %-9s wave%u code %6u vgprs %3u shared %5u bindings %2u\n", g.shaders[i].name.c_str(),
                            r.wave, r.codeBytes, r.vectorRegisters, r.sharedBytes, r.bindings);
            if (!keep.empty()) save(keep + "/" + std::to_string(i) + ".ngs", r.file.data(), r.file.size());
        }
        std::printf("shaders after merging: %zu\n", compiled.size());
        const std::vector<uint8_t> pack = writePack(g, compiled);
        save(argv[4], pack.data(), pack.size());
        std::printf("pack: %zu bytes, compiled in %.2f s\n", pack.size(), seconds() - built);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "lsfg-convert: %s\n", e.what());
        return 1;
    }
    return 0;
}
