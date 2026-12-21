// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LSFG_CONVERT_H
#define LSFG_CONVERT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum lsfgc_model { LSFGC_31, LSFGC_31_FAST, LSFGC_4, LSFGC_4_FAST };

struct lsfgc_request {
    const void *dll;
    size_t dll_bytes;
    uint32_t width, height;
    float flow;
    enum lsfgc_model model;
    int half_floats;
    void (*progress)(void *user, uint32_t done, uint32_t total);
    void *user;
};

int lsfgc_convert(const struct lsfgc_request *request, uint8_t **pack, size_t *pack_bytes, char *error, size_t error_bytes);
void lsfgc_free(uint8_t *pack);

#ifdef __cplusplus
}
#endif

#endif
