// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "graph.h"

namespace lsfgconv {

struct Compiled {
    std::vector<uint8_t> file;
    uint32_t codeBytes = 0, wave = 0, vectorRegisters = 0, scalarRegisters = 0, sharedBytes = 0, bindings = 0;
    std::string refused;
};

class Compiler {
public:
    Compiler();
    ~Compiler();
    Compiler(const Compiler&) = delete;
    Compiler& operator=(const Compiler&) = delete;
    Compiled compile(const std::vector<uint32_t>& spirv) const;
};

void mergeShaders(Graph& graph, std::vector<Compiled>& shaders);
std::vector<uint8_t> writePack(const Graph& graph, const std::vector<Compiled>& shaders);

}
