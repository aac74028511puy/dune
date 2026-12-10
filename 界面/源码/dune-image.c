#include "dune-image.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* 基础                                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    unsigned char *data;
    size_t len;
    size_t cap;
} IBuf;

static void ibuf_init(IBuf *b) { memset(b, 0, sizeof(*b)); }

static void ibuf_reserve(IBuf *b, size_t extra) {
    if (b->len + extra <= b->cap) return;
    size_t cap = b->cap ? b->cap : 1024;
    while (cap < b->len + extra) cap *= 2;
    unsigned char *p = (unsigned char *)realloc(b->data, cap);
    if (!p) {
        fprintf(stderr, "dune: out of memory\n");
        exit(1);
    }
    b->data = p;
    b->cap = cap;
}

static void ibuf_add(IBuf *b, const void *data, size_t n) {
    ibuf_reserve(b, n);
    if (n) memcpy(b->data + b->len, data, n);
    b->len += n;
}

static void ibuf_byte(IBuf *b, unsigned char v) { ibuf_add(b, &v, 1); }

static void ibuf_u32be(IBuf *b, uint32_t v) {
    unsigned char t[4] = {(unsigned char)(v >> 24), (unsigned char)(v >> 16),
                          (unsigned char)(v >> 8), (unsigned char)v};
    ibuf_add(b, t, 4);
}

static void ibuf_free(IBuf *b) {
    free(b->data);
    memset(b, 0, sizeof(*b));
}

static uint32_t rd_be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}
static uint16_t rd_le16(const unsigned char *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd_le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint32_t crc_table[256];
static int crc_ready = 0;

static void crc_init(void) {
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
    crc_ready = 1;
}

static uint32_t crc32_buf(const unsigned char *p, size_t n) {
    if (!crc_ready) crc_init();
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static uint32_t adler32_buf(const unsigned char *p, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; i++) {
        a = (a + p[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

/* ------------------------------------------------------------------ */
/* PNG 写出（stored deflate）                                          */
/* ------------------------------------------------------------------ */

static void png_chunk(IBuf *out, const char *type, const unsigned char *data,
                      size_t len) {
    ibuf_u32be(out, (uint32_t)len);
    size_t start = out->len;
    ibuf_add(out, type, 4);
    if (len) ibuf_add(out, data, len);
    uint32_t crc = crc32_buf(out->data + start, len + 4);
    ibuf_u32be(out, crc);
}

bool dune_png_write_rgba(const char *path, int w, int h, const uint32_t *px) {
    if (w <= 0 || h <= 0 || !px) return false;
    bool opaque = true;
    for (int i = 0; i < w * h; i++) {
        if (((px[i] >> 24) & 0xFF) != 0xFF) {
            opaque = false;
            break;
        }
    }
    int channels = opaque ? 3 : 4;
    size_t stride = (size_t)w * (size_t)channels;
    size_t raw_len = (stride + 1) * (size_t)h;
    unsigned char *raw = (unsigned char *)malloc(raw_len ? raw_len : 1);
    if (!raw) return false;
    size_t o = 0;
    for (int y = 0; y < h; y++) {
        raw[o++] = 0; /* filter: none */
        for (int x = 0; x < w; x++) {
            uint32_t c = px[(size_t)y * (size_t)w + (size_t)x];
            raw[o++] = (unsigned char)((c >> 16) & 0xFF);
            raw[o++] = (unsigned char)((c >> 8) & 0xFF);
            raw[o++] = (unsigned char)(c & 0xFF);
            if (!opaque) raw[o++] = (unsigned char)((c >> 24) & 0xFF);
        }
    }

    IBuf z;
    ibuf_init(&z);
    ibuf_byte(&z, 0x78);
    ibuf_byte(&z, 0x01);
    size_t pos = 0;
    while (pos < raw_len) {
        size_t n = raw_len - pos;
        if (n > 65535) n = 65535;
        bool final = pos + n == raw_len;
        ibuf_byte(&z, final ? 1 : 0);
        ibuf_byte(&z, (unsigned char)(n & 0xFF));
        ibuf_byte(&z, (unsigned char)((n >> 8) & 0xFF));
        uint16_t inv = (uint16_t)~(uint16_t)n;
        ibuf_byte(&z, (unsigned char)(inv & 0xFF));
        ibuf_byte(&z, (unsigned char)((inv >> 8) & 0xFF));
        ibuf_add(&z, raw + pos, n);
        pos += n;
    }
    uint32_t ad = adler32_buf(raw, raw_len);
    ibuf_u32be(&z, ad);
    free(raw);

    IBuf out;
    ibuf_init(&out);
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    ibuf_add(&out, sig, 8);
    unsigned char ihdr[13];
    ihdr[0] = (unsigned char)(w >> 24);
    ihdr[1] = (unsigned char)(w >> 16);
    ihdr[2] = (unsigned char)(w >> 8);
    ihdr[3] = (unsigned char)w;
    ihdr[4] = (unsigned char)(h >> 24);
    ihdr[5] = (unsigned char)(h >> 16);
    ihdr[6] = (unsigned char)(h >> 8);
    ihdr[7] = (unsigned char)h;
    ihdr[8] = 8;
    ihdr[9] = (unsigned char)(opaque ? 2 : 6);
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    png_chunk(&out, "IHDR", ihdr, 13);
    png_chunk(&out, "IDAT", z.data, z.len);
    png_chunk(&out, "IEND", NULL, 0);
    ibuf_free(&z);

    FILE *f = fopen(path, "wb");
    if (!f) {
        ibuf_free(&out);
        return false;
    }
    bool ok = fwrite(out.data, 1, out.len, f) == out.len;
    if (fclose(f) != 0) ok = false;
    ibuf_free(&out);
    return ok;
}

bool dune_ppm_write_rgba(const char *path, int w, int h, const uint32_t *px) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        unsigned char rgb[3] = {(unsigned char)((px[i] >> 16) & 0xFF),
                                (unsigned char)((px[i] >> 8) & 0xFF),
                                (unsigned char)(px[i] & 0xFF)};
        if (fwrite(rgb, 1, 3, f) != 3) {
            fclose(f);
            return false;
        }
    }
    return fclose(f) == 0;
}

/* ------------------------------------------------------------------ */
/* inflate                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    const unsigned char *data;
    size_t len;
    size_t pos;
    uint32_t bitbuf;
    int bitcnt;
    bool err;
} BitReader;

static int br_bits(BitReader *b, int n) {
    while (b->bitcnt < n) {
        if (b->pos >= b->len) {
            b->err = true;
            return 0;
        }
        b->bitbuf |= (uint32_t)b->data[b->pos++] << b->bitcnt;
        b->bitcnt += 8;
    }
    int v = (int)(b->bitbuf & ((1u << n) - 1u));
    b->bitbuf >>= n;
    b->bitcnt -= n;
    return v;
}

typedef struct {
    int count[16];
    int symbol[288];
} Huff;

static bool huff_build(Huff *h, const unsigned char *lengths, int n) {
    memset(h->count, 0, sizeof(h->count));
    for (int i = 0; i < n; i++) {
        if (lengths[i] > 15) return false;
        h->count[lengths[i]]++;
    }
    h->count[0] = 0;
    int left = 1;
    for (int len = 1; len <= 15; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return false;
    }
    int offs[16];
    memset(offs, 0, sizeof(offs));
    for (int len = 1; len < 15; len++)
        offs[len + 1] = offs[len] + h->count[len];
    for (int i = 0; i < n; i++) {
        if (lengths[i])
            h->symbol[offs[lengths[i]]++] = i;
    }
    return true;
}

static int huff_decode(BitReader *b, const Huff *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        code |= br_bits(b, 1);
        int count = h->count[len];
        if (code - first < count)
            return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    b->err = true;
    return -1;
}

static const int len_base[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11, 13,
                                 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const int len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const int dist_base[30] = {1,    2,    3,    4,    5,    7,     9,
                                  13,   17,   25,   33,   49,   65,    97,
                                  129,  193,  257,  385,  513,  769,   1025,
                                  1537, 2049, 3073, 4097, 6145, 8193,  12289,
                                  16385, 24577};
static const int dist_extra[30] = {0, 0, 0, 0, 1, 1, 2,  2,  3,  3,
                                   4, 4, 5, 5, 6, 6, 7,  7,  8,  8,
                                   9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static void fixed_tables(Huff *lit, Huff *dist) {
    static int ready = 0;
    static Huff sl, sd;
    if (!ready) {
        unsigned char l[288];
        for (int i = 0; i < 144; i++) l[i] = 8;
        for (int i = 144; i < 256; i++) l[i] = 9;
        for (int i = 256; i < 280; i++) l[i] = 7;
        for (int i = 280; i < 288; i++) l[i] = 8;
        huff_build(&sl, l, 288);
        unsigned char d[32];
        for (int i = 0; i < 32; i++) d[i] = 5;
        huff_build(&sd, d, 32);
        ready = 1;
    }
    *lit = sl;
    *dist = sd;
}

static bool inflate_stream(const unsigned char *src, size_t srclen, IBuf *out) {
    if (srclen < 2) return false;
    if ((src[0] & 0x0F) != 8) return false;
    if ((((unsigned)src[0] << 8) | src[1]) % 31 != 0) return false;
    if (src[1] & 0x20) return false; /* 不允许预置字典 */
    BitReader b;
    memset(&b, 0, sizeof(b));
    b.data = src;
    b.len = srclen;
    b.pos = 2;
    int final = 0;
    while (!final && !b.err) {
        final = br_bits(&b, 1);
        int type = br_bits(&b, 2);
        if (type == 0) {
            b.bitbuf = 0;
            b.bitcnt = 0;
            if (b.pos + 4 > b.len) return false;
            int len = b.data[b.pos] | (b.data[b.pos + 1] << 8);
            int nlen = b.data[b.pos + 2] | (b.data[b.pos + 3] << 8);
            b.pos += 4;
            if ((len ^ 0xFFFF) != nlen) return false;
            if (b.pos + (size_t)len > b.len) return false;
            ibuf_add(out, b.data + b.pos, (size_t)len);
            b.pos += (size_t)len;
        } else if (type == 1 || type == 2) {
            Huff lit, dist;
            if (type == 1) {
                fixed_tables(&lit, &dist);
            } else {
                int hlit = br_bits(&b, 5) + 257;
                int hdist = br_bits(&b, 5) + 1;
                int hclen = br_bits(&b, 4) + 4;
                static const int order[19] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                              11, 4,  12, 3, 13, 2, 14, 1, 15};
                unsigned char clen[19];
                memset(clen, 0, sizeof(clen));
                for (int i = 0; i < hclen; i++)
                    clen[order[i]] = (unsigned char)br_bits(&b, 3);
                Huff ch;
                if (!huff_build(&ch, clen, 19)) return false;
                int total = hlit + hdist;
                if (total > 320) return false;
                unsigned char *lens =
                    (unsigned char *)calloc((size_t)total, 1);
                if (!lens) return false;
                int i = 0;
                while (i < total) {
                    int sym = huff_decode(&b, &ch);
                    if (sym < 0) {
                        free(lens);
                        return false;
                    }
                    if (sym < 16) {
                        lens[i++] = (unsigned char)sym;
                    } else if (sym == 16) {
                        if (i == 0) {
                            free(lens);
                            return false;
                        }
                        int rep = 3 + br_bits(&b, 2);
                        unsigned char prev = lens[i - 1];
                        while (rep-- && i < total) lens[i++] = prev;
                    } else if (sym == 17) {
                        int rep = 3 + br_bits(&b, 3);
                        while (rep-- && i < total) lens[i++] = 0;
                    } else if (sym == 18) {
                        int rep = 11 + br_bits(&b, 7);
                        while (rep-- && i < total) lens[i++] = 0;
                    } else {
                        free(lens);
                        return false;
                    }
                }
                if (!huff_build(&lit, lens, hlit) ||
                    !huff_build(&dist, lens + hlit, hdist)) {
                    free(lens);
                    return false;
                }
                free(lens);
            }
            for (;;) {
                int sym = huff_decode(&b, &lit);
                if (sym < 0) return false;
                if (sym < 256) {
                    ibuf_byte(out, (unsigned char)sym);
                } else if (sym == 256) {
                    break;
                } else {
                    sym -= 257;
                    if (sym >= 29) return false;
                    int len = len_base[sym] + br_bits(&b, len_extra[sym]);
                    int dsym = huff_decode(&b, &dist);
                    if (dsym < 0 || dsym >= 30) return false;
                    int d = dist_base[dsym] + br_bits(&b, dist_extra[dsym]);
                    if (d <= 0 || (size_t)d > out->len) return false;
                    size_t start = out->len - (size_t)d;
                    for (int k = 0; k < len; k++)
                        ibuf_byte(out, out->data[start + (size_t)k]);
                }
            }
        } else {
            return false;
        }
    }
    return !b.err;
}

/* ------------------------------------------------------------------ */
/* PNG 读入                                                            */
/* ------------------------------------------------------------------ */

static int paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

static bool decode_png(const unsigned char *data, size_t len, DuneBitmap *out) {
    if (len < 8 || memcmp(data, "\x89PNG\r\n\x1a\n", 8) != 0) return false;
    int w = 0, h = 0, depth = 0, color = 0, interlace = 0;
    unsigned char palette[768];
    int npal = 0;
    IBuf idat;
    ibuf_init(&idat);
    size_t pos = 8;
    bool got_ihdr = false;
    while (pos + 12 <= len) {
        uint32_t clen = rd_be32(data + pos);
        const unsigned char *type = data + pos + 4;
        if (pos + 12 + clen > len) break;
        const unsigned char *cd = data + pos + 8;
        if (memcmp(type, "IHDR", 4) == 0 && clen >= 13) {
            w = (int)rd_be32(cd);
            h = (int)rd_be32(cd + 4);
            depth = cd[8];
            color = cd[9];
            interlace = cd[12];
            got_ihdr = true;
        } else if (memcmp(type, "PLTE", 4) == 0) {
            npal = (int)(clen / 3);
            if (npal > 256) npal = 256;
            memcpy(palette, cd, (size_t)npal * 3);
        } else if (memcmp(type, "IDAT", 4) == 0) {
            ibuf_add(&idat, cd, clen);
        } else if (memcmp(type, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + clen;
    }
    if (!got_ihdr || w <= 0 || h <= 0 || depth != 8 || interlace != 0 ||
        w > 20000 || h > 20000) {
        ibuf_free(&idat);
        return false;
    }
    int channels;
    switch (color) {
        case 0: channels = 1; break;
        case 2: channels = 3; break;
        case 3: channels = 1; break;
        case 4: channels = 2; break;
        case 6: channels = 4; break;
        default:
            ibuf_free(&idat);
            return false;
    }
    if (color == 3 && npal == 0) {
        ibuf_free(&idat);
        return false;
    }
    IBuf raw;
    ibuf_init(&raw);
    if (!inflate_stream(idat.data, idat.len, &raw)) {
        ibuf_free(&idat);
        ibuf_free(&raw);
        return false;
    }
    ibuf_free(&idat);
    size_t stride = (size_t)w * (size_t)channels;
    if (raw.len < (stride + 1) * (size_t)h) {
        ibuf_free(&raw);
        return false;
    }
    unsigned char *pixels = (unsigned char *)malloc(stride * (size_t)h);
    if (!pixels) {
        ibuf_free(&raw);
        return false;
    }
    size_t src = 0;
    for (int y = 0; y < h; y++) {
        int filter = raw.data[src++];
        unsigned char *row = pixels + (size_t)y * stride;
        memcpy(row, raw.data + src, stride);
        src += stride;
        unsigned char *prev = y ? pixels + (size_t)(y - 1) * stride : NULL;
        for (size_t i = 0; i < stride; i++) {
            int a = i >= (size_t)channels ? row[i - channels] : 0;
            int b = prev ? prev[i] : 0;
            int c = (prev && i >= (size_t)channels) ? prev[i - channels] : 0;
            switch (filter) {
                case 0: break;
                case 1: row[i] = (unsigned char)(row[i] + a); break;
                case 2: row[i] = (unsigned char)(row[i] + b); break;
                case 3: row[i] = (unsigned char)(row[i] + ((a + b) >> 1)); break;
                case 4: row[i] = (unsigned char)(row[i] + paeth(a, b, c)); break;
                default: free(pixels); ibuf_free(&raw); return false;
            }
        }
    }
    ibuf_free(&raw);
    uint32_t *px = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
    if (!px) {
        free(pixels);
        return false;
    }
    for (int y = 0; y < h; y++) {
        const unsigned char *row = pixels + (size_t)y * stride;
        for (int x = 0; x < w; x++) {
            int r = 0, g = 0, b = 0, a = 255;
            const unsigned char *p = row + (size_t)x * channels;
            if (color == 0) {
                r = g = b = p[0];
            } else if (color == 2) {
                r = p[0]; g = p[1]; b = p[2];
            } else if (color == 3) {
                int idx = p[0];
                if (idx < npal) {
                    r = palette[idx * 3];
                    g = palette[idx * 3 + 1];
                    b = palette[idx * 3 + 2];
                }
            } else if (color == 4) {
                r = g = b = p[0];
                a = p[1];
            } else {
                r = p[0]; g = p[1]; b = p[2]; a = p[3];
            }
            px[(size_t)y * (size_t)w + (size_t)x] =
                ((uint32_t)a << 24) | ((uint32_t)r << 16) |
                ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
    free(pixels);
    out->w = w;
    out->h = h;
    out->px = px;
    return true;
}

/* ------------------------------------------------------------------ */
/* BMP / PPM                                                           */
/* ------------------------------------------------------------------ */

static bool decode_bmp(const unsigned char *d, size_t len, DuneBitmap *out) {
    if (len < 54 || d[0] != 'B' || d[1] != 'M') return false;
    uint32_t off = rd_le32(d + 10);
    uint32_t dib = rd_le32(d + 14);
    if (dib < 40) return false;
    int32_t w = (int32_t)rd_le32(d + 18);
    int32_t h = (int32_t)rd_le32(d + 22);
    uint16_t bpp = rd_le16(d + 28);
    uint32_t comp = rd_le32(d + 30);
    if (w <= 0 || h == 0 || comp != 0 || (bpp != 24 && bpp != 32))
        return false;
    bool topdown = h < 0;
    if (h < 0) h = -h;
    if (w > 20000 || h > 20000) return false;
    size_t stride = ((size_t)w * bpp / 8 + 3) & ~(size_t)3;
    if (off + stride * (size_t)h > len) return false;
    uint32_t *px = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
    if (!px) return false;
    for (int y = 0; y < h; y++) {
        int sy = topdown ? y : h - 1 - y;
        const unsigned char *row = d + off + (size_t)sy * stride;
        for (int x = 0; x < w; x++) {
            const unsigned char *p = row + (size_t)x * (bpp / 8);
            uint32_t a = bpp == 32 ? p[3] : 255;
            px[(size_t)y * (size_t)w + (size_t)x] =
                (a << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) |
                p[0];
        }
    }
    out->w = w;
    out->h = h;
    out->px = px;
    return true;
}

static bool decode_ppm(const unsigned char *d, size_t len, DuneBitmap *out) {
    if (len < 8 || d[0] != 'P' || d[1] != '6') return false;
    size_t pos = 2;
    int vals[3] = {0, 0, 0};
    int vi = 0;
    while (vi < 3 && pos < len) {
        while (pos < len && (d[pos] == ' ' || d[pos] == '\n' ||
                             d[pos] == '\r' || d[pos] == '\t'))
            pos++;
        if (pos < len && d[pos] == '#') {
            while (pos < len && d[pos] != '\n') pos++;
            continue;
        }
        int v = 0;
        bool any = false;
        while (pos < len && d[pos] >= '0' && d[pos] <= '9') {
            v = v * 10 + (d[pos] - '0');
            pos++;
            any = true;
        }
        if (!any) return false;
        vals[vi++] = v;
    }
    if (vi < 3) return false;
    int w = vals[0], h = vals[1], maxv = vals[2];
    if (w <= 0 || h <= 0 || maxv <= 0 || maxv > 255) return false;
    while (pos < len && (d[pos] == ' ' || d[pos] == '\n' || d[pos] == '\r'))
        pos++;
    if (pos + (size_t)w * (size_t)h * 3 > len) return false;
    uint32_t *px = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
    if (!px) return false;
    for (int i = 0; i < w * h; i++) {
        uint32_t r = d[pos + (size_t)i * 3];
        uint32_t g = d[pos + (size_t)i * 3 + 1];
        uint32_t b = d[pos + (size_t)i * 3 + 2];
        px[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    out->w = w;
    out->h = h;
    out->px = px;
    return true;
}

DuneBitmap *dune_image_load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz <= 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    unsigned char *data = (unsigned char *)malloc((size_t)sz);
    if (!data) {
        fclose(f);
        return NULL;
    }
    if (fread(data, 1, (size_t)sz, f) != (size_t)sz) {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    DuneBitmap *b = (DuneBitmap *)calloc(1, sizeof(*b));
    if (!b) {
        free(data);
        return NULL;
    }
    bool ok = false;
    bool native = false;
    if ((unsigned char)data[0] == 0x89 && sz >= 8)
        ok = decode_png(data, (size_t)sz, b);
    else if (sz >= 2 && data[0] == 'B' && data[1] == 'M')
        ok = decode_bmp(data, (size_t)sz, b);
    else if (sz >= 2 && data[0] == 'P' && data[1] == '6')
        ok = decode_ppm(data, (size_t)sz, b);
    else {
#ifdef __APPLE__
        native = true;
#else
        ok = false;
#endif
    }
    free(data);
    if (native) {
        free(b);
#ifdef __APPLE__
        return dune_image_load_native(path);
#else
        return NULL;
#endif
    }
    if (!ok) {
        free(b);
        return NULL;
    }
    return b;
}

void dune_image_free(DuneBitmap *b) {
    if (!b) return;
    free(b->px);
    free(b);
}
