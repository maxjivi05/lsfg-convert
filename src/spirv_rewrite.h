// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace lsfgconv {

constexpr uint32_t kNone = 0xffffffffu;

struct Specialise {
    std::map<uint32_t, uint32_t> push;
    std::map<uint32_t, uint32_t> uniform;
    std::set<uint32_t> whiteBorder;
    std::set<uint32_t> floatStores;
    bool fineWeights = false;
};

enum class Use : uint8_t { Block, Read, Write };

struct Resource {
    Use use = Use::Block;
    uint32_t binding = 0;
    uint32_t element = 0;
    uint32_t layer = 0;
    uint32_t sampler = kNone;
    uint32_t format = 0;
    bool operator<(const Resource& o) const;
};

struct Shader {
    std::vector<uint32_t> words;
    std::vector<Resource> resources;
    uint32_t local[3] = {0, 0, 0};
};

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

Shader rewrite(const std::vector<uint32_t>& words, const Specialise& spec);

}
