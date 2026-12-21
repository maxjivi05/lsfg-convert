// SPDX-License-Identifier: GPL-3.0-or-later
#include "dll.h"

#include <cstring>

#include "spirv_rewrite.h"

namespace lsfgconv {

bool Blob::spirv() const { return size >= 20 && size % 4 == 0 && !std::memcmp(data, "\x03\x02\x23\x07", 4); }
bool Blob::dxbc() const { return size >= 32 && !std::memcmp(data, "DXBC", 4); }

std::vector<uint32_t> Blob::words() const {
    std::vector<uint32_t> w(size / 4);
    std::memcpy(w.data(), data, w.size() * 4);
    return w;
}

namespace {

class Pe {
public:
    Pe(const uint8_t* d, size_t n) : data(d), size(n) {
        if (u16(0) != 0x5a4d) throw Error("not a Windows library");
        const uint32_t pe = u32(0x3c);
        if (u32(pe) != 0x4550) throw Error("not a Windows library");
        sections = u16(size_t(pe) + 6);
        table = size_t(pe) + 24 + u16(size_t(pe) + 20);
        const size_t directories = size_t(pe) + 24 + (u16(size_t(pe) + 24) == 0x20b ? 112 : 96);
        root = offset(u32(directories + 16));
    }

    std::map<uint32_t, Blob> shaders() const {
        std::map<uint32_t, Blob> out;
        uint32_t named = kNamed;
        each(root, [&](uint32_t type, uint32_t names) {
            if (type != 10 || !(names >> 31)) return;
            each(root + (names & 0x7fffffffu), [&](uint32_t name, uint32_t languages) {
                if (!(languages >> 31)) return;
                if (name >> 31) name = named++;
                else if (name > 0xffff) return;
                each(root + (languages & 0x7fffffffu), [&](uint32_t, uint32_t leaf) {
                    if (leaf >> 31 || out.count(name)) return;
                    Blob b;
                    const size_t at = offset(u32(root + leaf));
                    b.size = u32(root + leaf + 4);
                    if (at > size || size - at < b.size) throw Error("a shader outside the file");
                    b.data = data + at;
                    if (b.spirv() || b.dxbc()) out[name] = b;
                });
            });
        });
        return out;
    }

private:
    const uint8_t* data;
    size_t size, table = 0, root = 0;
    uint32_t sections = 0;

    uint16_t u16(size_t at) const {
        if (at > size || size - at < 2) throw Error("a cut file");
        return static_cast<uint16_t>(data[at] | data[at + 1] << 8);
    }
    uint32_t u32(size_t at) const { return u16(at) | static_cast<uint32_t>(u16(at + 2)) << 16; }

    size_t offset(uint32_t rva) const {
        for (uint32_t i = 0; i < sections; i++) {
            const size_t s = table + i * size_t(40);
            const uint32_t virtualSize = u32(s + 8), start = u32(s + 12), rawSize = u32(s + 16);
            if (rva >= start && rva - start < (virtualSize > rawSize ? virtualSize : rawSize))
                return size_t(u32(s + 20)) + (rva - start);
        }
        throw Error("a broken resource table");
    }

    template <typename F>
    void each(size_t directory, F&& f) const {
        const uint32_t count = u16(directory + 12) + u16(directory + 14);
        for (uint32_t i = 0; i < count; i++) f(u32(directory + 16 + i * size_t(8)), u32(directory + 20 + i * size_t(8)));
    }
};

}

std::map<uint32_t, Blob> readShaders(const uint8_t* file, size_t size) { return Pe(file, size).shaders(); }

}
