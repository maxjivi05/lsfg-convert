// SPDX-License-Identifier: GPL-3.0-or-later
#include "lsfg_convert.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "compile.h"

using namespace lsfgconv;

int lsfgc_convert(const lsfgc_request* q, uint8_t** pack, size_t* packBytes, char* error, size_t errorBytes) {
    try {
        Options o;
        o.frame = {q->width, q->height};
        o.flow = q->flow;
        o.model = static_cast<Model>(q->model);
        o.half = q->half_floats != 0;
        Graph g = buildGraph(readShaders(static_cast<const uint8_t*>(q->dll), q->dll_bytes), o);
        std::vector<Compiled> compiled;
        {
            const Compiler c;
            for (const GraphShader& s : g.shaders) {
                compiled.push_back(c.compile(s.words));
                if (!compiled.back().refused.empty())
                    throw Error("shader " + s.name + " refused: " + compiled.back().refused);
                if (q->progress)
                    q->progress(q->user, static_cast<uint32_t>(compiled.size()), static_cast<uint32_t>(g.shaders.size()));
            }
        }
        mergeShaders(g, compiled);
        const std::vector<uint8_t> out = writePack(g, compiled);
        *pack = static_cast<uint8_t*>(std::malloc(out.size()));
        if (!*pack) throw Error("no memory");
        std::memcpy(*pack, out.data(), out.size());
        *packBytes = out.size();
        return 0;
    } catch (const std::exception& e) {
        if (error && errorBytes) std::snprintf(error, errorBytes, "%s", e.what());
        return -1;
    }
}

void lsfgc_free(uint8_t* pack) { std::free(pack); }
