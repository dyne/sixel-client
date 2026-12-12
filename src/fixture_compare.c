/*
 * Copyright (C) 2026-2027 Dyne.org foundation
 * Designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/*
 * Exact RGB comparison for canonical binary PPM reference crops.
 * This portable fixture utility has no terminal, X11 or SDL dependencies.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static unsigned char *load(const char *path, size_t *size, unsigned *w, unsigned *h)
{
    FILE *f = fopen(path, "rb");
    unsigned maxval;
    unsigned char *data = NULL;
    if (!f) {
        perror(path);
        return NULL;
    }
    if (fscanf(f, "P6\n%u %u\n%u", w, h, &maxval) != 3 ||
        maxval != 255 || !*w || !*h || fgetc(f) != '\n' ||
        *w > SIZE_MAX / 3 / *h) {
        fprintf(stderr, "%s: invalid canonical P6 header\n", path);
        goto end;
    }
    *size = (size_t)*w * *h * 3;
    /* Bound fixture allocation independently of malformed input dimensions. */
    if (*size > 64 * 1024 * 1024) {
        fprintf(stderr, "%s: fixture exceeds 64 MiB limit\n", path);
        goto end;
    }
    data = malloc(*size);
    if (!data || fread(data, 1, *size, f) != *size || fgetc(f) != EOF) {
        fprintf(stderr, "%s: invalid RGB payload\n", path);
        free(data);
        data = NULL;
    }
end:
    fclose(f);
    return data;
}

int main(int argc, char **argv)
{
    size_t na = 0, nb = 0, mismatches = 0;
    unsigned wa = 0, ha = 0, wb = 0, hb = 0;
    unsigned char *a, *b;
    if (argc != 3) {
        fprintf(stderr, "usage: sixel-fixture-compare EXPECTED.ppm ACTUAL.ppm\n");
        return 2;
    }
    a = load(argv[1], &na, &wa, &ha);
    b = load(argv[2], &nb, &wb, &hb);
    if (!a || !b) {
        free(a);
        free(b);
        return 2;
    }
    if (wa != wb || ha != hb) {
        fprintf(stderr, "geometry differs: %ux%u versus %ux%u\n", wa, ha, wb, hb);
        free(a);
        free(b);
        return 1;
    }
    for (size_t i = 0; i < na; i += 3) {
        if (memcmp(a + i, b + i, 3)) {
            if (!mismatches)
                fprintf(stderr, "first different pixel: %zu,%zu\n", i / 3 % wa, i / 3 / wa);
            ++mismatches;
        }
    }
    printf("%ux%u: %zu different pixels\n", wa, ha, mismatches);
    free(a);
    free(b);
    return mismatches ? 1 : 0;
}
