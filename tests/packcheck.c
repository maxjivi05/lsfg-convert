// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdio.h>
#include <stdlib.h>

#include "gpu/ng_graph.h"

#define FGNG_FILE_MAX 0xa0000u
#define FGNG_FIXED_MAX 0x160000u

int main(int argc, char **argv)
{
    static struct ng_graph g;
    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (!f)
            return 1;
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        rewind(f);
        void *p = aligned_alloc(16, ((size_t)n + 15) / 16 * 16);
        if (!p || fread(p, 1, (size_t)n, f) != (size_t)n)
            return 1;
        fclose(f);
        const struct ngp_header *h = p;
        int rc = ng_graph_check(p, (uint64_t)n);
        printf("%s: check %d", argv[i], rc);
        if (rc == 0) {
            for (uint32_t slots = 1; slots <= 2; slots++) {
                rc = ng_graph_open(&g, p, (uint64_t)n, h->frame_w, h->frame_h, slots, 4, 0x10000);
                printf(", open(%u) %d", slots, rc);
            }
        }
        if (rc != 0) {
            printf("\n");
            return 1;
        }
        uint32_t words[2] = { 0, 0 }, barriers[2] = { 0, 0 };
        for (uint32_t l = 0; l < h->list_count; l++) {
            const uint32_t w = ng_graph_list_words(&g, l, 1);
            uint32_t b = 0;
            for (uint32_t k = 0; k < g.lists[l].pass_count; k++)
                b += g.pass_flags[g.lists[l].first_pass + k] & NG_GRAPH_BARRIER;
            if (w > words[g.lists[l].kind])
                words[g.lists[l].kind] = w, barriers[g.lists[l].kind] = b;
        }
        printf("\n  file %ld (FGNG's limit %u, %s), fixed %llu (limit %u, %s), images %u of %.1f MiB (%.1f MiB placed)\n"
               "  words %u a frame + %u an added frame, barriers %u + %u, address %u\n",
               n, FGNG_FILE_MAX, n <= (long)FGNG_FILE_MAX ? "fits" : "TOO LARGE", (unsigned long long)g.fixed_bytes, FGNG_FIXED_MAX,
               g.fixed_bytes <= FGNG_FIXED_MAX ? "fits" : "TOO LARGE", g.work_images, (double)g.work_bytes / 1048576.0,
               (double)g.images_bytes / 1048576.0, words[0], words[1], barriers[0], barriers[1], g.address32_hi);
        free(p);
    }
    return 0;
}
