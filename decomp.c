/* Vendored decompressors: miniz (gzip/DEFLATE) + XZ Embedded (.xz). */
#include "thigh.h"

#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "miniz.h"
/* xz_config.h (pulled in by xz_private.h) enables this for the decoder .c
   files; define it here too so the public header exposes xz_crc64_init(). */
#define XZ_USE_CRC64
#include "xz.h"

void *gunzip_buf(const void *data, size_t len, size_t *out_len)
{
    const unsigned char *p = data;
    if (len < 18 || p[0] != 0x1f || p[1] != 0x8b || p[2] != 8) return NULL;
    unsigned flg = p[3];
    size_t pos = 10;
    if (flg & 4) { /* FEXTRA */
        if (pos + 2 > len) return NULL;
        size_t xlen = p[pos] | ((size_t)p[pos + 1] << 8);
        pos += 2;
        if (pos + xlen > len) return NULL;
        pos += xlen;
    }
    if (flg & 8) { /* FNAME */
        while (pos < len && p[pos]) pos++;
        pos++;
    }
    if (flg & 16) { /* FCOMMENT */
        while (pos < len && p[pos]) pos++;
        pos++;
    }
    if (flg & 2) pos += 2; /* FHCRC */
    if (pos + 8 > len) return NULL;

    /* Last 8 bytes are CRC32 + ISIZE, not part of the DEFLATE stream. */
    size_t deflate_len = len - pos - 8;
    size_t n = 0;
    void *out = tinfl_decompress_mem_to_heap(p + pos, deflate_len, &n, 0);
    if (!out) return NULL;
    *out_len = n;
    return out;
}

void *unxz_buf(const void *data, size_t len, size_t *out_len)
{
    /* XZ Embedded requires generated CRC tables before any decoder use. */
    static int crc_ready = 0;
    if (!crc_ready) {
        xz_crc32_init();
        xz_crc64_init();
        crc_ready = 1;
    }
    struct xz_dec *d = xz_dec_init(XZ_SINGLE, 0);
    if (!d) return NULL;

    /* Single-call mode needs the complete stream and a large enough output
       buffer. On XZ_BUF_ERROR the decoder rewinds in_pos/out_pos, so we can
       simply retry with a bigger buffer (e.g. coreutils expands 6.7 MiB -> 66 MiB). */
    size_t cap = len > (64u << 20) ? len * 4 : (64u << 20);
    for (int attempt = 0; attempt < 8; attempt++) {
        unsigned char *out = malloc(cap);
        if (!out) { xz_dec_end(d); return NULL; }

        struct xz_buf b;
        memset(&b, 0, sizeof(b));
        b.in = (const unsigned char *)data;
        b.in_size = len;
        b.out = out;
        b.out_size = cap;

        enum xz_ret r = xz_dec_run(d, &b);
        if (r == XZ_STREAM_END) {
            xz_dec_end(d);
            *out_len = b.out_pos;
            return out;
        }
        free(out);
        if (r != XZ_BUF_ERROR) { xz_dec_end(d); return NULL; }
        cap *= 2;
    }
    xz_dec_end(d);
    return NULL;
}
