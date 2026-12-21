// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/spirv_rewrite.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
    std::vector<uint32_t> w(b.size() / 4);
    std::copy(b.begin(), b.end(), reinterpret_cast<char*>(w.data()));
    lsfgconv::Specialise s;
    for (int i = 3; i < argc; i++) {
        unsigned a = 0, v = 0;
        char k = 0;
        if (std::sscanf(argv[i], "%c%u=%u", &k, &a, &v) >= 2) {
            if (k == 'p') s.push[a] = v;
            if (k == 'u') s.uniform[a] = v;
            if (k == 'w') s.whiteBorder.insert(a);
        }
    }
    try {
        const auto out = lsfgconv::rewrite(w, s);
        std::ofstream o(argv[2], std::ios::binary);
        o.write(reinterpret_cast<const char*>(out.words.data()), static_cast<long>(out.words.size() * 4));
        for (const auto& r : out.resources)
            std::printf("%s%u.%u.%u%s ", r.use == lsfgconv::Use::Block ? "B" : r.use == lsfgconv::Use::Read ? "R" : "W",
                        r.binding, r.element, r.layer, r.sampler == lsfgconv::kNone ? "" : ("/" + std::to_string(r.sampler)).c_str());
        std::printf("| %zu words\n", out.words.size());
    } catch (const lsfgconv::Error& e) {
        std::printf("%s\n", e.what());
        return 1;
    }
}
