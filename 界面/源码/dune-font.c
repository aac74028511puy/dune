/*
 * TrueType 解析与光栅化。实现要点：
 *   - 支持 .ttf 与 .ttc（取指定字体序号）；
 *   - cmap format 4 / 12，glyf 简单轮廓与复合轮廓；
 *   - 二次贝塞尔曲线自适应展平；
 *   - 4 倍纵向子采样 + 精确横向覆盖率的非零环绕扫描线填充；
 *   - 字形蒙版按 (字体, 字形, 像素字号, 粗体) 缓存。
 */
#include "dune-font.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    float x, y;
    unsigned char on;
} FPoint;

typedef struct {
    FPoint *pts;
    int n;
    int cap;
    int *ends;
    int ncont;
    int cap_cont;
} Outline;

typedef struct {
    float x0, y0, x1, y1;
} Edge;

typedef struct {
    Edge *e;
    int n;
    int cap;
} EdgeList;

struct DuneFont {
    unsigned char *data;
    size_t size;
    uint32_t base;
    uint32_t cmap_off;
    uint32_t glyf_off;
    uint32_t loca_off;
    uint32_t hmtx_off;
    uint32_t kern_off;
    uint32_t kern_len;
    uint16_t num_glyphs;
    uint16_t num_hmetrics;
    int loca_format;
    int cmap_format;
    float units_per_em;
    float ascent_units;
    float descent_units;
    float line_gap_units;
    char path[1024];
    int ttc_index;
};

typedef struct GlyphEntry {
    struct GlyphEntry *next;
    const DuneFont *font;
    int glyph;
    int px;
    int bold;
    DuneGlyphMask mask;
} GlyphEntry;

#define GLYPH_BUCKETS 4096
static GlyphEntry *g_cache[GLYPH_BUCKETS];
static size_t g_cache_bytes = 0;

size_t df_cache_bytes(void) { return g_cache_bytes; }

void df_cache_flush(void) {
    for (int i = 0; i < GLYPH_BUCKETS; i++) {
        GlyphEntry *e = g_cache[i];
        while (e) {
            GlyphEntry *next = e->next;
            free(e->mask.mask);
            free(e);
            e = next;
        }
        g_cache[i] = NULL;
    }
    g_cache_bytes = 0;
}

static uint16_t rd16(const unsigned char *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static int16_t rds16(const unsigned char *p) {
    return (int16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static uint32_t rd32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static bool in_range(const DuneFont *f, uint64_t off, uint64_t need) {
    return off <= f->size && need <= f->size - off;
}

static uint32_t find_table(const DuneFont *f, const char *tag) {
    if (!in_range(f, f->base + 12, 16)) return 0;
    const unsigned char *p = f->data + f->base;
    uint16_t n = rd16(p + 4);
    for (uint16_t i = 0; i < n; i++) {
        uint64_t rec = (uint64_t)f->base + 12 + (uint64_t)i * 16;
        if (!in_range(f, rec, 16)) return 0;
        const unsigned char *r = f->data + rec;
        if (memcmp(r, tag, 4) == 0) {
            uint32_t off = rd32(r + 8);
            if (off >= f->size) return 0;
            return off;
        }
    }
    return 0;
}

static void outline_init(Outline *o) {
    memset(o, 0, sizeof(*o));
}

static void outline_free(Outline *o) {
    free(o->pts);
    free(o->ends);
    memset(o, 0, sizeof(*o));
}

static void outline_add_point(Outline *o, float x, float y, int on) {
    if (o->n == o->cap) {
        o->cap = o->cap ? o->cap * 2 : 64;
        o->pts = (FPoint *)realloc(o->pts, (size_t)o->cap * sizeof(FPoint));
        if (!o->pts) exit(1);
    }
    o->pts[o->n].x = x;
    o->pts[o->n].y = y;
    o->pts[o->n].on = (unsigned char)(on ? 1 : 0);
    o->n++;
}

static void outline_end_contour(Outline *o) {
    if (o->ncont == o->cap_cont) {
        o->cap_cont = o->cap_cont ? o->cap_cont * 2 : 8;
        o->ends = (int *)realloc(o->ends, (size_t)o->cap_cont * sizeof(int));
        if (!o->ends) exit(1);
    }
    o->ends[o->ncont++] = o->n - 1;
}

static bool parse_simple_glyph(const DuneFont *f, uint32_t off, uint32_t len,
                               Outline *o) {
    if (len < 10 || !in_range(f, off, len)) return false;
    const unsigned char *p = f->data + off;
    int ncont = rds16(p);
    if (ncont < 0 || ncont > 4096) return false;
    if (!in_range(f, off + 10, (uint64_t)ncont * 2 + 2)) return false;
    const unsigned char *ends = p + 10;
    int total = ncont ? rds16(ends + (ncont - 1) * 2) + 1 : 0;
    if (total < 0 || total > 100000) return false;
    uint32_t pos = 10 + (uint32_t)ncont * 2;
    if (!in_range(f, off + pos, 2)) return false;
    uint16_t ilen = rd16(p + pos);
    pos += 2 + ilen;
    if (!in_range(f, off + pos, 0)) return false;

    unsigned char *flags = (unsigned char *)calloc((size_t)(total ? total : 1), 1);
    int *xs = (int *)calloc((size_t)(total ? total : 1), sizeof(int));
    int *ys = (int *)calloc((size_t)(total ? total : 1), sizeof(int));
    if (!flags || !xs || !ys) exit(1);

    int i = 0;
    while (i < total) {
        if (!in_range(f, off + pos, 1)) goto bad;
        unsigned char fl = p[pos++];
        flags[i++] = fl;
        if (fl & 8) {
            if (!in_range(f, off + pos, 1)) goto bad;
            int rep = p[pos++];
            for (int k = 0; k < rep && i < total; k++) flags[i++] = fl;
        }
    }
    int x = 0;
    for (i = 0; i < total; i++) {
        if (flags[i] & 2) {
            if (!in_range(f, off + pos, 1)) goto bad;
            unsigned char d = p[pos++];
            x += (flags[i] & 16) ? d : -(int)d;
        } else if (!(flags[i] & 16)) {
            if (!in_range(f, off + pos, 2)) goto bad;
            x += rds16(p + pos);
            pos += 2;
        }
        xs[i] = x;
    }
    int y = 0;
    for (i = 0; i < total; i++) {
        if (flags[i] & 4) {
            if (!in_range(f, off + pos, 1)) goto bad;
            unsigned char d = p[pos++];
            y += (flags[i] & 32) ? d : -(int)d;
        } else if (!(flags[i] & 32)) {
            if (!in_range(f, off + pos, 2)) goto bad;
            y += rds16(p + pos);
            pos += 2;
        }
        ys[i] = y;
    }

    int start = 0;
    for (int c = 0; c < ncont; c++) {
        int end = rds16(ends + c * 2);
        if (end < start || end >= total) goto bad;
        for (int k = start; k <= end; k++)
            outline_add_point(o, (float)xs[k], (float)ys[k],
                              (flags[k] & 1) != 0);
        outline_end_contour(o);
        start = end + 1;
    }
    free(flags);
    free(xs);
    free(ys);
    return true;
bad:
    free(flags);
    free(xs);
    free(ys);
    return false;
}

static bool parse_composite_glyph(const DuneFont *f, uint32_t off, uint32_t len,
                                  Outline *o, int depth);

static bool glyph_outline(const DuneFont *f, int gid, Outline *o, int depth) {
    if (depth > 8 || gid < 0 || gid >= f->num_glyphs) return false;
    uint32_t loca = f->loca_off;
    uint32_t start, end;
    if (f->loca_format == 0) {
        if (!in_range(f, loca + (uint64_t)gid * 2, 4)) return false;
        start = (uint32_t)rd16(f->data + loca + (uint64_t)gid * 2) * 2u;
        end = (uint32_t)rd16(f->data + loca + (uint64_t)(gid + 1) * 2) * 2u;
    } else {
        if (!in_range(f, loca + (uint64_t)gid * 4, 8)) return false;
        start = rd32(f->data + loca + (uint64_t)gid * 4);
        end = rd32(f->data + loca + (uint64_t)(gid + 1) * 4);
    }
    if (end <= start) return true; /* 空字形，例如空格 */
    uint32_t goff = f->glyf_off + start;
    uint32_t glen = end - start;
    if (!in_range(f, goff, glen) || glen < 10) return false;
    int ncont = rds16(f->data + goff);
    if (ncont >= 0)
        return parse_simple_glyph(f, goff, glen, o);
    return parse_composite_glyph(f, goff, glen, o, depth);
}

static bool parse_composite_glyph(const DuneFont *f, uint32_t off, uint32_t len,
                                  Outline *o, int depth) {
    (void)len;
    const unsigned char *p = f->data + off;
    uint32_t pos = 10;
    int guard = 0;
    for (;;) {
        if (++guard > 64 || !in_range(f, off + pos, 4)) return false;
        uint16_t flags = rd16(p + pos);
        uint16_t gid = rd16(p + pos + 2);
        pos += 4;
        int a = 0, b = 0;
        if (flags & 1) {
            if (!in_range(f, off + pos, 4)) return false;
            a = rds16(p + pos);
            b = rds16(p + pos + 2);
            pos += 4;
        } else {
            if (!in_range(f, off + pos, 2)) return false;
            a = (int8_t)p[pos];
            b = (int8_t)p[pos + 1];
            pos += 2;
        }
        float dx = 0, dy = 0;
        float xx = 1, xy = 0, yx = 0, yy = 1;
        if (flags & 2) {
            dx = (float)a;
            dy = (float)b;
        }
        if (flags & 8) {
            if (!in_range(f, off + pos, 2)) return false;
            xx = yy = (float)rds16(p + pos) / 16384.0f;
            pos += 2;
        } else if (flags & 64) {
            if (!in_range(f, off + pos, 4)) return false;
            xx = (float)rds16(p + pos) / 16384.0f;
            yy = (float)rds16(p + pos + 2) / 16384.0f;
            pos += 4;
        } else if (flags & 128) {
            if (!in_range(f, off + pos, 8)) return false;
            xx = (float)rds16(p + pos) / 16384.0f;
            xy = (float)rds16(p + pos + 2) / 16384.0f;
            yx = (float)rds16(p + pos + 4) / 16384.0f;
            yy = (float)rds16(p + pos + 6) / 16384.0f;
            pos += 8;
        }
        Outline sub;
        outline_init(&sub);
        if (!glyph_outline(f, gid, &sub, depth + 1)) {
            outline_free(&sub);
            return false;
        }
        int start = 0;
        for (int c = 0; c < sub.ncont; c++) {
            int end = sub.ends[c];
            for (int i = start; i <= end; i++) {
                float x = sub.pts[i].x, y = sub.pts[i].y;
                float tx = xx * x + xy * y + dx;
                float ty = yx * x + yy * y + dy;
                outline_add_point(o, tx, ty, sub.pts[i].on);
            }
            outline_end_contour(o);
            start = end + 1;
        }
        outline_free(&sub);
        if (!(flags & 32)) break;
    }
    return true;
}

static void edges_init(EdgeList *e) { memset(e, 0, sizeof(*e)); }
static void edges_free(EdgeList *e) {
    free(e->e);
    memset(e, 0, sizeof(*e));
}
static void edges_add(EdgeList *e, float x0, float y0, float x1, float y1) {
    if (fabsf(y1 - y0) < 1e-6f) return;
    if (e->n == e->cap) {
        e->cap = e->cap ? e->cap * 2 : 128;
        e->e = (Edge *)realloc(e->e, (size_t)e->cap * sizeof(Edge));
        if (!e->e) exit(1);
    }
    e->e[e->n].x0 = x0;
    e->e[e->n].y0 = y0;
    e->e[e->n].x1 = x1;
    e->e[e->n].y1 = y1;
    e->n++;
}

static float dist_to_line(float px, float py, float x0, float y0, float x1,
                          float y1) {
    float dx = x1 - x0, dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    if (len2 < 1e-8f) return hypotf(px - x0, py - y0);
    float t = ((px - x0) * dx + (py - y0) * dy) / len2;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    return hypotf(px - (x0 + t * dx), py - (y0 + t * dy));
}

static void flatten_quad(EdgeList *edges, float x0, float y0, float x1,
                         float y1, float x2, float y2, int depth) {
    if (depth >= 8) {
        edges_add(edges, x0, y0, x2, y2);
        return;
    }
    float d = dist_to_line(x1, y1, x0, y0, x2, y2);
    if (d <= 0.18f) {
        edges_add(edges, x0, y0, x2, y2);
        return;
    }
    float x01 = (x0 + x1) * 0.5f, y01 = (y0 + y1) * 0.5f;
    float x12 = (x1 + x2) * 0.5f, y12 = (y1 + y2) * 0.5f;
    float xm = (x01 + x12) * 0.5f, ym = (y01 + y12) * 0.5f;
    flatten_quad(edges, x0, y0, x01, y01, xm, ym, depth + 1);
    flatten_quad(edges, xm, ym, x12, y12, x2, y2, depth + 1);
}

/* 把字体单位轮廓转成屏幕像素边（y 向下）。 */
static void outline_to_edges(const Outline *o, float scale, float dx,
                             float dy, EdgeList *edges) {
    for (int c = 0; c < o->ncont; c++) {
        int start = c == 0 ? 0 : o->ends[c - 1] + 1;
        int end = o->ends[c];
        int count = end - start + 1;
        if (count <= 1) continue;
        /* 找第一个在曲线上的点；没有就取首尾中点。 */
        int first_on = -1;
        for (int i = 0; i < count; i++) {
            if (o->pts[start + i].on) {
                first_on = i;
                break;
            }
        }
        float sx, sy;
        int begin;
        if (first_on < 0) {
            FPoint a = o->pts[start + count - 1];
            FPoint b = o->pts[start];
            sx = (a.x + b.x) * 0.5f;
            sy = (a.y + b.y) * 0.5f;
            begin = 0;
        } else {
            sx = o->pts[start + first_on].x;
            sy = o->pts[start + first_on].y;
            begin = first_on + 1;
        }
#define PX(p) (((p).x * scale) + dx)
#define PY(p) (-((p).y * scale) + dy)
        float curx = sx * scale + dx;
        float cury = -sy * scale + dy;
        for (int k = 0; k < count; k++) {
            int idx = (begin + k) % count;
            FPoint pt = o->pts[start + idx];
            if (pt.on) {
                float nx = PX(pt), ny = PY(pt);
                edges_add(edges, curx, cury, nx, ny);
                curx = nx;
                cury = ny;
            } else {
                FPoint nxt = o->pts[start + (idx + 1) % count];
                float ex, ey;
                if (nxt.on) {
                    ex = PX(nxt);
                    ey = PY(nxt);
                    flatten_quad(edges, curx, cury, PX(pt), PY(pt), ex, ey, 0);
                    curx = ex;
                    cury = ey;
                    k++;
                } else {
                    ex = (PX(pt) + PX(nxt)) * 0.5f;
                    ey = (PY(pt) + PY(nxt)) * 0.5f;
                    flatten_quad(edges, curx, cury, PX(pt), PY(pt), ex, ey, 0);
                    curx = ex;
                    cury = ey;
                }
            }
        }
        edges_add(edges, curx, cury, sx * scale + dx, -sy * scale + dy);
#undef PX
#undef PY
    }
}

typedef struct {
    float x;
    int dir;
} Crossing;

static int cmp_crossing(const void *a, const void *b) {
    float xa = ((const Crossing *)a)->x;
    float xb = ((const Crossing *)b)->x;
    return xa < xb ? -1 : (xa > xb ? 1 : 0);
}

static void add_span(float *acc, int w, int h, int row, float xa, float xb) {
    if (row < 0 || row >= h) return;
    if (xa < 0) xa = 0;
    if (xb > (float)w) xb = (float)w;
    if (xb <= xa) return;
    int p0 = (int)floorf(xa);
    int p1 = (int)ceilf(xb);
    if (p1 > w) p1 = w;
    for (int px = p0; px < p1; px++) {
        float l = xa > (float)px ? xa : (float)px;
        float r = xb < (float)(px + 1) ? xb : (float)(px + 1);
        if (r > l) acc[(size_t)row * (size_t)w + (size_t)px] += (r - l) * 0.25f;
    }
}

static void rasterize_edges(const EdgeList *edges, int w, int h, int left,
                            int top, float *acc) {
    for (int row = 0; row < h; row++) {
        for (int sub = 0; sub < 4; sub++) {
            float y = (float)(top + row) + ((float)sub + 0.5f) * 0.25f;
            Crossing *cr = (Crossing *)malloc((size_t)(edges->n ? edges->n : 1) *
                                              sizeof(Crossing));
            int nc = 0;
            for (int i = 0; i < edges->n; i++) {
                const Edge *e = &edges->e[i];
                float y0 = e->y0, y1 = e->y1;
                if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) {
                    float t = (y - y0) / (y1 - y0);
                    cr[nc].x = e->x0 + t * (e->x1 - e->x0) - (float)left;
                    cr[nc].dir = y1 > y0 ? 1 : -1;
                    nc++;
                }
            }
            if (nc > 1) {
                qsort(cr, (size_t)nc, sizeof(Crossing), cmp_crossing);
                int wind = 0;
                float start = 0;
                for (int i = 0; i < nc; i++) {
                    int old = wind;
                    wind += cr[i].dir;
                    if (old == 0 && wind != 0) {
                        start = cr[i].x;
                    } else if (old != 0 && wind == 0) {
                        add_span(acc, w, h, row, start, cr[i].x);
                    }
                }
            }
            free(cr);
        }
    }
}

static GlyphEntry *glyph_cache_get(const DuneFont *f, int gid, int px,
                                   int bold) {
    unsigned hash = ((unsigned)(uintptr_t)f >> 4) ^ (unsigned)gid * 2654435761u ^
                    (unsigned)px * 97u ^ (unsigned)bold * 131u;
    hash %= GLYPH_BUCKETS;
    for (GlyphEntry *e = g_cache[hash]; e; e = e->next) {
        if (e->font == f && e->glyph == gid && e->px == px &&
            e->bold == bold)
            return e;
    }
    return NULL;
}

static void glyph_cache_put(const DuneFont *f, int gid, int px, int bold,
                            DuneGlyphMask mask) {
    unsigned hash = ((unsigned)(uintptr_t)f >> 4) ^ (unsigned)gid * 2654435761u ^
                    (unsigned)px * 97u ^ (unsigned)bold * 131u;
    hash %= GLYPH_BUCKETS;
    GlyphEntry *e = (GlyphEntry *)calloc(1, sizeof(*e));
    if (!e) exit(1);
    e->font = f;
    e->glyph = gid;
    e->px = px;
    e->bold = bold;
    e->mask = mask;
    e->next = g_cache[hash];
    g_cache[hash] = e;
    g_cache_bytes += (size_t)mask.w * (size_t)mask.h;
}

static DuneGlyphMask make_mask(DuneFont *f, int gid, int px, bool bold) {
    DuneGlyphMask m;
    memset(&m, 0, sizeof(m));
    Outline o;
    outline_init(&o);
    if (!glyph_outline(f, gid, &o, 0) || o.n == 0) {
        outline_free(&o);
        return m;
    }
    float scale = (float)px / f->units_per_em;
    EdgeList edges;
    edges_init(&edges);
    outline_to_edges(&o, scale, 0, 0, &edges);
    if (edges.n == 0) {
        outline_free(&o);
        edges_free(&edges);
        return m;
    }
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (int i = 0; i < edges.n; i++) {
        Edge *e = &edges.e[i];
        float xs[2] = {e->x0, e->x1};
        float ys[2] = {e->y0, e->y1};
        for (int k = 0; k < 2; k++) {
            if (xs[k] < minx) minx = xs[k];
            if (xs[k] > maxx) maxx = xs[k];
            if (ys[k] < miny) miny = ys[k];
            if (ys[k] > maxy) maxy = ys[k];
        }
    }
    if (bold) maxx += 1.0f;
    int left = (int)floorf(minx) - 1;
    int top = (int)floorf(miny) - 1;
    int right = (int)ceilf(maxx) + 1;
    int bottom = (int)ceilf(maxy) + 1;
    int w = right - left;
    int h = bottom - top;
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048) {
        outline_free(&o);
        edges_free(&edges);
        return m;
    }
    float *acc = (float *)calloc((size_t)w * (size_t)h, sizeof(float));
    if (!acc) exit(1);
    rasterize_edges(&edges, w, h, left, top, acc);
    if (bold) {
        EdgeList shifted;
        edges_init(&shifted);
        outline_to_edges(&o, scale, 0.8f, 0, &shifted);
        float *acc2 = (float *)calloc((size_t)w * (size_t)h, sizeof(float));
        if (!acc2) exit(1);
        rasterize_edges(&shifted, w, h, left, top, acc2);
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
            if (acc2[i] > acc[i]) acc[i] = acc2[i];
        }
        free(acc2);
        edges_free(&shifted);
    }
    unsigned char *mask = (unsigned char *)malloc((size_t)w * (size_t)h);
    if (!mask) exit(1);
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
        float v = acc[i];
        if (v < 0) v = 0;
        if (v > 1) v = 1;
        mask[i] = (unsigned char)(v * 255.0f + 0.5f);
    }
    free(acc);
    outline_free(&o);
    edges_free(&edges);
    m.mask = mask;
    m.w = w;
    m.h = h;
    m.bx = left;
    m.by = top;
    int adv = (int)lroundf(df_advance(f, gid, (float)px));
    if (adv < 0) adv = 0;
    m.advance = adv + (bold ? 1 : 0);
    return m;
}

const DuneGlyphMask *df_mask(DuneFont *f, int glyph, float pixel_size,
                             bool bold) {
    if (!f || !f->data) return NULL;
    int px = (int)lroundf(pixel_size);
    if (px < 1) px = 1;
    if (px > 512) px = 512;
    int b = bold ? 1 : 0;
    GlyphEntry *e = glyph_cache_get(f, glyph, px, b);
    if (e) return &e->mask;
    DuneGlyphMask m = make_mask(f, glyph, px, bold);
    glyph_cache_put(f, glyph, px, b, m);
    e = glyph_cache_get(f, glyph, px, b);
    return e ? &e->mask : NULL;
}

static int cmap_lookup4(const DuneFont *f, uint32_t off, int cp) {
    if (!in_range(f, off, 16)) return 0;
    const unsigned char *p = f->data + off;
    uint16_t seg2 = rd16(p + 6);
    int seg = seg2 / 2;
    if (seg == 0) return 0;
    uint32_t end_off = off + 14;
    uint32_t start_off = end_off + (uint32_t)seg2 + 2;
    uint32_t delta_off = start_off + (uint32_t)seg2;
    uint32_t range_off = delta_off + (uint32_t)seg2;
    if (!in_range(f, end_off, (uint64_t)seg2 + 2) ||
        !in_range(f, range_off, (uint64_t)seg2))
        return 0;
    int lo = 0, hi = seg - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int end = rd16(f->data + end_off + (uint64_t)mid * 2);
        if (cp > end)
            lo = mid + 1;
        else {
            int start = rd16(f->data + start_off + (uint64_t)mid * 2);
            if (cp < start)
                hi = mid - 1;
            else {
                int delta = rds16(f->data + delta_off + (uint64_t)mid * 2);
                int range = rd16(f->data + range_off + (uint64_t)mid * 2);
                if (range == 0) return (cp + delta) & 0xFFFF;
                uint32_t addr = range_off + (uint64_t)mid * 2 + (uint32_t)range +
                                (uint32_t)(cp - start) * 2;
                if (!in_range(f, addr, 2)) return 0;
                int gid = rd16(f->data + addr);
                if (gid != 0) gid = (gid + delta) & 0xFFFF;
                return gid;
            }
        }
    }
    return 0;
}

static int cmap_lookup12(const DuneFont *f, uint32_t off, int cp) {
    if (!in_range(f, off, 16)) return 0;
    const unsigned char *p = f->data + off;
    uint32_t ngroups = rd32(p + 12);
    if (ngroups > 100000) return 0;
    if (!in_range(f, off + 16, (uint64_t)ngroups * 12)) return 0;
    uint32_t lo = 0, hi = ngroups;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        const unsigned char *g = p + 16 + (uint64_t)mid * 12;
        uint32_t start = rd32(g), end = rd32(g + 4);
        if ((uint32_t)cp < start)
            hi = mid;
        else if ((uint32_t)cp > end)
            lo = mid + 1;
        else
            return (int)(rd32(g + 8) + (uint32_t)(cp - (int)start));
    }
    return 0;
}

int df_glyph_index(DuneFont *f, int codepoint) {
    if (!f || !f->data) return 0;
    if (f->cmap_format == 12)
        return cmap_lookup12(f, f->cmap_off, codepoint);
    return cmap_lookup4(f, f->cmap_off, codepoint);
}

float df_advance(DuneFont *f, int glyph, float pixel_size) {
    if (!f || !f->data || f->num_hmetrics == 0) return pixel_size * 0.5f;
    int g = glyph;
    if (g < 0) g = 0;
    if (g >= f->num_glyphs) g = f->num_glyphs - 1;
    uint32_t off = f->hmtx_off + (uint32_t)(g < f->num_hmetrics ? g
                                                                 : f->num_hmetrics - 1) *
                                     4u;
    if (!in_range(f, off, 2)) return pixel_size * 0.5f;
    int adv = rd16(f->data + off);
    return (float)adv * pixel_size / f->units_per_em;
}

float df_units_per_em(DuneFont *f) { return f ? f->units_per_em : 0; }
float df_ascent(DuneFont *f, float pixel_size) {
    return f ? f->ascent_units * pixel_size / f->units_per_em : 0;
}
float df_descent(DuneFont *f, float pixel_size) {
    return f ? -f->descent_units * pixel_size / f->units_per_em : 0;
}
float df_line_gap(DuneFont *f, float pixel_size) {
    return f ? f->line_gap_units * pixel_size / f->units_per_em : 0;
}
int df_glyph_count(DuneFont *f) { return f ? f->num_glyphs : 0; }
bool df_valid(const DuneFont *f) { return f && f->data; }

static bool parse_ttc(const unsigned char *data, size_t size, int index,
                      uint32_t *base) {
    if (size < 12 || memcmp(data, "ttcf", 4) != 0) return false;
    uint32_t n = rd32(data + 8);
    if (n == 0 || n > 4096) return false;
    if ((uint64_t)12 + (uint64_t)n * 4 > size) return false;
    if (index < 0 || (uint32_t)index >= n) index = 0;
    uint32_t off = rd32(data + 12 + (uint32_t)index * 4);
    if (off >= size) return false;
    *base = off;
    return true;
}

DuneFont *df_open(const char *path, int ttc_index) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz <= 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);
    unsigned char *data = (unsigned char *)malloc((size_t)sz);
    if (!data) {
        fclose(fp);
        return NULL;
    }
    if (fread(data, 1, (size_t)sz, fp) != (size_t)sz) {
        free(data);
        fclose(fp);
        return NULL;
    }
    fclose(fp);

    DuneFont *f = (DuneFont *)calloc(1, sizeof(*f));
    if (!f) {
        free(data);
        return NULL;
    }
    f->data = data;
    f->size = (size_t)sz;
    f->ttc_index = ttc_index;
    snprintf(f->path, sizeof(f->path), "%s", path);
    f->base = 0;
    if (sz >= 4 && memcmp(data, "ttcf", 4) == 0) {
        if (!parse_ttc(data, f->size, ttc_index, &f->base)) goto bad;
    }
    if (!in_range(f, f->base, 12)) goto bad;
    uint32_t version = rd32(data + f->base);
    if (version != 0x00010000 && memcmp(data + f->base, "true", 4) != 0 &&
        memcmp(data + f->base, "OTTO", 4) != 0)
        goto bad;
    if (memcmp(data + f->base, "OTTO", 4) == 0) goto bad; /* CFF 字体不支持 */

    uint32_t head = find_table(f, "head");
    uint32_t hhea = find_table(f, "hhea");
    uint32_t maxp = find_table(f, "maxp");
    uint32_t cmap = find_table(f, "cmap");
    uint32_t glyf = find_table(f, "glyf");
    uint32_t loca = find_table(f, "loca");
    uint32_t hmtx = find_table(f, "hmtx");
    if (!head || !hhea || !maxp || !cmap || !glyf || !loca || !hmtx) goto bad;
    if (!in_range(f, head, 54) || !in_range(f, hhea, 36) ||
        !in_range(f, maxp, 6))
        goto bad;
    f->units_per_em = (float)rd16(data + head + 18);
    if (f->units_per_em < 16) f->units_per_em = 1000;
    f->loca_format = rds16(data + head + 50);
    f->num_glyphs = rd16(data + maxp + 4);
    f->num_hmetrics = rd16(data + hhea + 34);
    f->ascent_units = (float)rds16(data + hhea + 4);
    f->descent_units = (float)rds16(data + hhea + 6);
    f->line_gap_units = (float)rds16(data + hhea + 8);
    if (f->ascent_units <= 0) f->ascent_units = f->units_per_em * 0.8f;
    if (f->descent_units >= 0) f->descent_units = -f->units_per_em * 0.2f;
    if (f->num_hmetrics == 0) goto bad;
    f->glyf_off = glyf;
    f->loca_off = loca;
    f->hmtx_off = hmtx;

    /* 选择 cmap 子表：优先 format 12 的 Unicode 全量映射。 */
    uint32_t cmap4 = 0, cmap12 = 0;
    if (!in_range(f, cmap, 4)) goto bad;
    uint16_t ntables = rd16(data + cmap + 2);
    for (uint16_t i = 0; i < ntables; i++) {
        uint32_t rec = cmap + 4 + (uint32_t)i * 8;
        if (!in_range(f, rec, 8)) break;
        uint16_t platform = rd16(data + rec);
        uint16_t encoding = rd16(data + rec + 2);
        uint32_t sub = cmap + rd32(data + rec + 4);
        if (!in_range(f, sub, 4)) continue;
        uint16_t fmt = rd16(data + sub);
        bool unicode = platform == 0 || platform == 3;
        if (!unicode) continue;
        if (fmt == 12 && encoding <= 10 && !cmap12) cmap12 = sub;
        if (fmt == 4 && !cmap4) cmap4 = sub;
    }
    if (cmap12) {
        f->cmap_off = cmap12;
        f->cmap_format = 12;
    } else if (cmap4) {
        f->cmap_off = cmap4;
        f->cmap_format = 4;
    } else {
        goto bad;
    }
    f->kern_off = find_table(f, "kern");
    f->kern_len = 0;
    return f;
bad:
    free(data);
    free(f);
    return NULL;
}

void df_close(DuneFont *f) {
    if (!f) return;
    free(f->data);
    free(f);
}
