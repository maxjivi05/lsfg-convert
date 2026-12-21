// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "dll.h"
#include "spirv_rewrite.h"

namespace lsfgconv {

enum class Format : uint8_t { Rgba8, R8, Rgba16f, Rg16f, R16f };
enum class Role : uint8_t { Work, Newer, Added, Older, Scratch };

struct Size {
    uint32_t w = 0, h = 0;
};

struct Image {
    Size size;
    Format format = Format::Rgba8;
    Role role = Role::Work;
    std::string name;
};

struct Bind {
    uint32_t binding = 0;
    Use use = Use::Block;
    bool zeroEdge = false;
    uint32_t image = 0;
};

struct Pass {
    uint32_t shader = 0;
    uint32_t groupsX = 0, groupsY = 0;
    std::vector<Bind> binds;
};

struct List {
    bool added = false;
    uint32_t state = 0;
    std::vector<Pass> passes;
};

struct GraphShader {
    std::string name;
    std::vector<uint32_t> words;
};

struct Graph {
    Size frame;
    uint32_t states = 0;
    std::vector<uint8_t> block;
    uint32_t phaseAt = 0;
    std::vector<Image> images;
    std::vector<GraphShader> shaders;
    std::vector<List> lists;
};

enum class Model : uint8_t { Lsfg31, Lsfg31Fast, Lsfg4, Lsfg4Fast };

struct Options {
    Size frame;
    float flow = 0.5f;
    Model model = Model::Lsfg31;
    bool half = false;
    bool share = true;
    bool oldWiring = false;
    bool fineWeights = false;
};

Graph buildGraph(const std::map<uint32_t, Blob>& shaders, const Options& options);

std::string describe(const Graph& graph);

}
