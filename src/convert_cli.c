// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "lsfg_convert.h"

static void progress(void *user, uint32_t done, uint32_t total)
{
    (void)user;
    if (done % 10 == 0 || done == total)
        printf("%u of %u\n", done, total);
}

int main(int argc, char **argv)
{
    if (argc != 7) {
        fprintf(stderr, "usage: lsfg-convert-c <your .dll> <width> <height> <flow percent> <model 0..3> <out.ngp>\n");
        return 2;
    }
    umask(077);
    struct lsfgc_request q;
    memset(&q, 0, sizeof q);
    FILE *f = fopen(argv[1], "rb");
    if (!f)
        return 1;
    fseek(f, 0, SEEK_END);
    q.dll_bytes = (size_t)ftell(f);
    rewind(f);
    void *dll = malloc(q.dll_bytes);
    if (!dll || fread(dll, 1, q.dll_bytes, f) != q.dll_bytes)
        return 1;
    fclose(f);
    q.dll = dll;
    q.width = (uint32_t)atoi(argv[2]);
    q.height = (uint32_t)atoi(argv[3]);
    q.flow = (float)atof(argv[4]) / 100.0f;
    q.model = (enum lsfgc_model)atoi(argv[5]);
    q.progress = progress;
    uint8_t *pack = 0;
    size_t bytes = 0;
    char error[256];
    if (lsfgc_convert(&q, &pack, &bytes, error, sizeof error) != 0) {
        fprintf(stderr, "lsfg-convert: %s\n", error);
        return 1;
    }
    f = fopen(argv[6], "wb");
    const int bad = !f || fwrite(pack, 1, bytes, f) != bytes || fclose(f) != 0;
    lsfgc_free(pack);
    free(dll);
    return bad;
}
