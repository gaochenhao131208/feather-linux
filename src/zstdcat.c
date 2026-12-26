/*
 * zstdcat.c - minimal zstd decompressor (stdin/file -> stdout)
 * Used by Feather Linux's mini dpkg to unpack control.tar.zst / data.tar.zst
 * (Ubuntu 22.04 .deb packages are zstd-compressed by default).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

int main(int argc, char **argv)
{
    FILE *in = stdin;
    if (argc > 1 && strcmp(argv[1], "-") != 0) {
        in = fopen(argv[1], "rb");
        if (!in) { perror(argv[1]); return 1; }
    }
    ZSTD_DStream *ds = ZSTD_createDStream();
    if (!ds) { fprintf(stderr, "zstdcat: out of memory\n"); return 1; }
    ZSTD_initDStream(ds);
    size_t in_cap = ZSTD_DStreamInSize(), out_cap = ZSTD_DStreamOutSize();
    void *ib = malloc(in_cap), *ob = malloc(out_cap);
    if (!ib || !ob) { fprintf(stderr, "zstdcat: out of memory\n"); return 1; }
    for (;;) {
        size_t n = fread(ib, 1, in_cap, in);
        if (n == 0) break;
        ZSTD_inBuffer input = { ib, n, 0 };
        while (input.pos < input.size) {
            ZSTD_outBuffer output = { ob, out_cap, 0 };
            size_t ret = ZSTD_decompressStream(ds, &output, &input);
            if (ZSTD_isError(ret)) {
                fprintf(stderr, "zstdcat: %s\n", ZSTD_getErrorName(ret));
                return 1;
            }
            if (output.pos && fwrite(ob, 1, output.pos, stdout) != output.pos) return 1;
        }
    }
    fflush(stdout);
    ZSTD_freeDStream(ds);
    free(ib); free(ob);
    return 0;
}