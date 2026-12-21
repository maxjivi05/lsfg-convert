// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace lsfgconv {

struct Blob {
    const uint8_t* data = nullptr;
    uint32_t size = 0;
    bool spirv() const;
    bool dxbc() const;
    std::vector<uint32_t> words() const;
};

constexpr uint32_t kNamed = 0x10000;

std::map<uint32_t, Blob> readShaders(const uint8_t* file, size_t size);

}
