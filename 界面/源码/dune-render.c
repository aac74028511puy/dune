#include "dune-render.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dune-font.h"
#include "dune-image.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------------ */
/* 颜色与混合                                                          */
/* ------------------------------------------------------------------ */

uint32_t dc_mix(uint32_t a, uint32_t b, float t) {
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    int ar = (int)((a >> 16) & 0xFF), ag = (int)((a >> 8) & 0xFF),
        ab = (int)(a & 0xFF);
    int br = (int)((b >> 16) & 0xFF), bg = (int)((b >> 8) & 0xFF),
        bb = (int)(b & 0xFF);
    int r = (int)lrintf((float)ar + ((float)br - (float)ar) * t);
    int g = (int)lrintf((float)ag + ((float)bg - (float)ag) * t);
    int bl = (int)lrintf((float)ab + ((float)bb - (float)ab) * t);
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (bl < 0) bl = 0;
    if (bl > 255) bl = 255;
    return DC_RGB(r, g, bl);
}

uint32_t dc_lighten(uint32_t color, float amount) {
    return dc_mix(color, 0xFFFFFF, amount);
}

uint32_t dc_darken(uint32_t color, float amount) {
    return dc_mix(color, 0x000000, amount);
}

uint32_t dc_alpha_blend(uint32_t under, uint32_t over, float alpha) {
    if (alpha <= 0) return under;
    if (alpha >= 1) return over;
    return dc_mix(under, over, alpha);
}

/* ------------------------------------------------------------------ */
/* 画布                                                                */
/* ------------------------------------------------------------------ */

DuneCanvas *dc_new(int width, int height, float scale) {
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    if (scale < 0.1f) scale = 0.1f;
    DuneCanvas *c = (DuneCanvas *)calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->w = width;
    c->h = height;
    c->scale = scale;
    c->pixels = (uint32_t *)calloc((size_t)width * (size_t)height,
                                   sizeof(uint32_t));
    if (!c->pixels) {
        free(c);
        return NULL;
    }
    c->owns_pixels = true;
    c->clip[0] = 0;
    c->clip[1] = 0;
    c->clip[2] = width;
    c->clip[3] = height;
    return c;
}

void dc_free(DuneCanvas *c) {
    if (!c) return;
    if (c->owns_pixels) free(c->pixels);
    free(c);
}

void dc_resize(DuneCanvas *c, int width, int height) {
    if (!c || width < 1 || height < 1) return;
    if (width == c->w && height == c->h) return;
    uint32_t *p = (uint32_t *)realloc(c->pixels,
                                      (size_t)width * (size_t)height * 4);
    if (!p) return;
    c->pixels = p;
    c->w = width;
    c->h = height;
    c->clip[0] = 0;
    c->clip[1] = 0;
    c->clip[2] = width;
    c->clip[3] = height;
    c->clip_depth = 0;
}

int dc_logical_width(const DuneCanvas *c) {
    return c ? (int)lroundf((float)c->w / c->scale) : 0;
}
int dc_logical_height(const DuneCanvas *c) {
    return c ? (int)lroundf((float)c->h / c->scale) : 0;
}

static inline bool clip_ok(const DuneCanvas *c, int x, int y) {
    return x >= c->clip[0] && y >= c->clip[1] &&
           x < c->clip[0] + c->clip[2] && y < c->clip[1] + c->clip[3];
}

static inline uint32_t blend_color(uint32_t dst, uint32_t src, int sa) {
    if (sa <= 0) return dst;
    if (sa > 255) sa = 255;
    int sr = (int)((src >> 16) & 0xFF);
    int sg = (int)((src >> 8) & 0xFF);
    int sb = (int)(src & 0xFF);
    int da = (int)((dst >> 24) & 0xFF);
    int dr = (int)((dst >> 16) & 0xFF);
    int dg = (int)((dst >> 8) & 0xFF);
    int db = (int)(dst & 0xFF);
    int ia = 255 - sa;
    int outa = sa + da * ia / 255;
    if (outa <= 0) return 0;
    int r = (sr * sa + dr * da * ia / 255) / outa;
    int g = (sg * sa + dg * da * ia / 255) / outa;
    int b = (sb * sa + db * da * ia / 255) / outa;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return ((uint32_t)outa << 24) | ((uint32_t)r << 16) |
           ((uint32_t)g << 8) | (uint32_t)b;
}

static inline void put_px(DuneCanvas *c, int x, int y, uint32_t color,
                          int sa) {
    if (sa <= 0 || !clip_ok(c, x, y)) return;
    size_t i = (size_t)y * (size_t)c->w + (size_t)x;
    c->pixels[i] = blend_color(c->pixels[i], color, sa);
}

static inline void put_px_f(DuneCanvas *c, int x, int y, uint32_t color,
                            float alpha) {
    int sa = (int)lrintf(alpha * 255.0f);
    put_px(c, x, y, color, sa);
}

static inline void put_rgba(DuneCanvas *c, int x, int y, uint32_t color,
                            float alpha) {
    int sa = (int)lrintf((float)((color >> 24) & 0xFF) * alpha);
    put_px(c, x, y, color & 0xFFFFFFu, sa);
}

void dc_clear(DuneCanvas *c, uint32_t color) {
    if (!c) return;
    uint32_t v = 0xFF000000u | (color & 0xFFFFFFu);
    size_t n = (size_t)c->w * (size_t)c->h;
    for (size_t i = 0; i < n; i++) c->pixels[i] = v;
}

void dc_clear_alpha(DuneCanvas *c, uint32_t color, float alpha) {
    if (!c) return;
    for (int y = 0; y < c->h; y++)
        for (int x = 0; x < c->w; x++)
            put_px_f(c, x, y, color, alpha);
}

void dc_pixel(DuneCanvas *c, float x, float y, uint32_t color, float alpha) {
    if (!c) return;
    int px = (int)floorf(x * c->scale);
    int py = (int)floorf(y * c->scale);
    put_px_f(c, px, py, color, alpha);
}

/* ------------------------------------------------------------------ */
/* 矩形 / 圆角 / 圆 / 线                                                */
/* ------------------------------------------------------------------ */

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void fill_sdf(DuneCanvas *c, float x, float y, float w, float h,
                     float radius, uint32_t color, float alpha) {
    if (!c || alpha <= 0) return;
    float s = c->scale;
    float X = x * s, Y = y * s, W = w * s, H = h * s, R = radius * s;
    if (W <= 0 || H <= 0) return;
    float x0 = X, y0 = Y, x1 = X + W, y1 = Y + H;
    int minx = (int)floorf(x0) - 2, maxx = (int)ceilf(x1) + 2;
    int miny = (int)floorf(y0) - 2, maxy = (int)ceilf(y1) + 2;
    if (minx < c->clip[0]) minx = c->clip[0];
    if (miny < c->clip[1]) miny = c->clip[1];
    if (maxx > c->clip[0] + c->clip[2]) maxx = c->clip[0] + c->clip[2];
    if (maxy > c->clip[1] + c->clip[3]) maxy = c->clip[1] + c->clip[3];
    float halfw = W * 0.5f, halfh = H * 0.5f;
    float cx = X + halfw, cy = Y + halfh;
    float rr = R;
    if (rr > halfw) rr = halfw;
    if (rr > halfh) rr = halfh;
    if (rr < 0) rr = 0;
    for (int py = miny; py < maxy; py++) {
        float fy = (float)py + 0.5f;
        for (int px = minx; px < maxx; px++) {
            float fx = (float)px + 0.5f;
            float d;
            if (rr <= 0.001f) {
                float dx = fabsf(fx - (X + W * 0.5f)) - W * 0.5f;
                float dy = fabsf(fy - (Y + H * 0.5f)) - H * 0.5f;
                d = fmaxf(dx, dy);
            } else {
                float qx = fabsf(fx - cx) - (halfw - rr);
                float qy = fabsf(fy - cy) - (halfh - rr);
                float ax = fmaxf(qx, 0.0f), ay = fmaxf(qy, 0.0f);
                d = sqrtf(ax * ax + ay * ay) + fminf(fmaxf(qx, qy), 0.0f) - rr;
            }
            float cov = clampf(0.5f - d, 0.0f, 1.0f);
            if (cov > 0) put_px_f(c, px, py, color, alpha * cov);
        }
    }
}

void dc_rect(DuneCanvas *c, float x, float y, float w, float h,
             uint32_t color, float alpha) {
    fill_sdf(c, x, y, w, h, 0, color, alpha);
}

void dc_round_rect(DuneCanvas *c, float x, float y, float w, float h,
                   float radius, uint32_t color, float alpha) {
    fill_sdf(c, x, y, w, h, radius, color, alpha);
}

void dc_stroke_round_rect(DuneCanvas *c, float x, float y, float w, float h,
                          float radius, float width, uint32_t color,
                          float alpha) {
    if (!c || alpha <= 0 || width <= 0) return;
    float s = c->scale;
    float X = x * s, Y = y * s, W = w * s, H = h * s, R = radius * s;
    float halfw = W * 0.5f, halfh = H * 0.5f;
    float cx = X + halfw, cy = Y + halfh;
    if (R > halfw) R = halfw;
    if (R > halfh) R = halfh;
    if (R < 0) R = 0;
    float hw = width * s * 0.5f;
    int minx = (int)floorf(X - hw) - 2, maxx = (int)ceilf(X + W + hw) + 2;
    int miny = (int)floorf(Y - hw) - 2, maxy = (int)ceilf(Y + H + hw) + 2;
    if (minx < c->clip[0]) minx = c->clip[0];
    if (miny < c->clip[1]) miny = c->clip[1];
    if (maxx > c->clip[0] + c->clip[2]) maxx = c->clip[0] + c->clip[2];
    if (maxy > c->clip[1] + c->clip[3]) maxy = c->clip[1] + c->clip[3];
    for (int py = miny; py < maxy; py++) {
        float fy = (float)py + 0.5f;
        for (int px = minx; px < maxx; px++) {
            float fx = (float)px + 0.5f;
            float qx = fabsf(fx - cx) - (halfw - R);
            float qy = fabsf(fy - cy) - (halfh - R);
            float ax = fmaxf(qx, 0.0f), ay = fmaxf(qy, 0.0f);
            float d = sqrtf(ax * ax + ay * ay) + fminf(fmaxf(qx, qy), 0.0f) - R;
            float sd = fabsf(d) - hw;
            float cov = clampf(0.5f - sd, 0.0f, 1.0f);
            if (cov > 0) put_px_f(c, px, py, color, alpha * cov);
        }
    }
}

void dc_circle(DuneCanvas *c, float cx, float cy, float r, uint32_t color,
               float alpha) {
    if (!c || alpha <= 0 || r <= 0) return;
    float s = c->scale;
    float CX = cx * s, CY = cy * s, R = r * s;
    int minx = (int)floorf(CX - R) - 2, maxx = (int)ceilf(CX + R) + 2;
    int miny = (int)floorf(CY - R) - 2, maxy = (int)ceilf(CY + R) + 2;
    if (minx < c->clip[0]) minx = c->clip[0];
    if (miny < c->clip[1]) miny = c->clip[1];
    if (maxx > c->clip[0] + c->clip[2]) maxx = c->clip[0] + c->clip[2];
    if (maxy > c->clip[1] + c->clip[3]) maxy = c->clip[1] + c->clip[3];
    for (int py = miny; py < maxy; py++) {
        float fy = (float)py + 0.5f;
        for (int px = minx; px < maxx; px++) {
            float fx = (float)px + 0.5f;
            float d = hypotf(fx - CX, fy - CY) - R;
            float cov = clampf(0.5f - d, 0.0f, 1.0f);
            if (cov > 0) put_px_f(c, px, py, color, alpha * cov);
        }
    }
}

void dc_ring(DuneCanvas *c, float cx, float cy, float r, float width,
             uint32_t color, float alpha) {
    if (!c || alpha <= 0 || r <= 0 || width <= 0) return;
    float s = c->scale;
    float CX = cx * s, CY = cy * s, R = r * s, hw = width * s * 0.5f;
    int minx = (int)floorf(CX - R - hw) - 2, maxx = (int)ceilf(CX + R + hw) + 2;
    int miny = (int)floorf(CY - R - hw) - 2, maxy = (int)ceilf(CY + R + hw) + 2;
    if (minx < c->clip[0]) minx = c->clip[0];
    if (miny < c->clip[1]) miny = c->clip[1];
    if (maxx > c->clip[0] + c->clip[2]) maxx = c->clip[0] + c->clip[2];
    if (maxy > c->clip[1] + c->clip[3]) maxy = c->clip[1] + c->clip[3];
    for (int py = miny; py < maxy; py++) {
        float fy = (float)py + 0.5f;
        for (int px = minx; px < maxx; px++) {
            float fx = (float)px + 0.5f;
            float d = fabsf(hypotf(fx - CX, fy - CY) - R) - hw;
            float cov = clampf(0.5f - d, 0.0f, 1.0f);
            if (cov > 0) put_px_f(c, px, py, color, alpha * cov);
        }
    }
}

void dc_line(DuneCanvas *c, float x1, float y1, float x2, float y2,
             float width, uint32_t color, float alpha) {
    if (!c || alpha <= 0) return;
    float s = c->scale;
    float ax = x1 * s, ay = y1 * s, bx = x2 * s, by = y2 * s;
    float hw = fmaxf(width * s * 0.5f, 0.5f);
    int minx = (int)floorf(fminf(ax, bx) - hw) - 1;
    int maxx = (int)ceilf(fmaxf(ax, bx) + hw) + 1;
    int miny = (int)floorf(fminf(ay, by) - hw) - 1;
    int maxy = (int)ceilf(fmaxf(ay, by) + hw) + 1;
    if (minx < c->clip[0]) minx = c->clip[0];
    if (miny < c->clip[1]) miny = c->clip[1];
    if (maxx > c->clip[0] + c->clip[2]) maxx = c->clip[0] + c->clip[2];
    if (maxy > c->clip[1] + c->clip[3]) maxy = c->clip[1] + c->clip[3];
    float dx = bx - ax, dy = by - ay;
    float len2 = dx * dx + dy * dy;
    for (int py = miny; py < maxy; py++) {
        float fy = (float)py + 0.5f;
        for (int px = minx; px < maxx; px++) {
            float fx = (float)px + 0.5f;
            float t = len2 > 1e-8f
                          ? ((fx - ax) * dx + (fy - ay) * dy) / len2
                          : 0.0f;
            t = clampf(t, 0.0f, 1.0f);
            float qx = ax + t * dx, qy = ay + t * dy;
            float d = hypotf(fx - qx, fy - qy) - hw;
            float cov = clampf(0.5f - d, 0.0f, 1.0f);
            if (cov > 0) put_px_f(c, px, py, color, alpha * cov);
        }
    }
}

static bool angle_in_arc(float ang, float start, float end) {
    float s = fmodf(start, 360.0f);
    float e = fmodf(end, 360.0f);
    if (s < 0) s += 360.0f;
    if (e < 0) e += 360.0f;
    if (end - start >= 360.0f) return true;
    if (s <= e) return ang >= s && ang <= e;
    return ang >= s || ang <= e;
}

void dc_arc(DuneCanvas *c, float cx, float cy, float r, float start_deg,
            float end_deg, float width, uint32_t color, float alpha) {
    if (!c || alpha <= 0 || r <= 0 || width <= 0) return;
    float s = c->scale;
    float CX = cx * s, CY = cy * s, R = r * s, hw = width * s * 0.5f;
    int minx = (int)floorf(CX - R - hw) - 2, maxx = (int)ceilf(CX + R + hw) + 2;
    int miny = (int)floorf(CY - R - hw) - 2, maxy = (int)ceilf(CY + R + hw) + 2;
    if (minx < c->clip[0]) minx = c->clip[0];
    if (miny < c->clip[1]) miny = c->clip[1];
    if (maxx > c->clip[0] + c->clip[2]) maxx = c->clip[0] + c->clip[2];
    if (maxy > c->clip[1] + c->clip[3]) maxy = c->clip[1] + c->clip[3];
    for (int py = miny; py < maxy; py++) {
        float fy = (float)py + 0.5f;
        for (int px = minx; px < maxx; px++) {
            float fx = (float)px + 0.5f;
            float dist = hypotf(fx - CX, fy - CY);
            float ang = atan2f(fy - CY, fx - CX) * 180.0f / (float)M_PI;
            if (ang < 0) ang += 360.0f;
            if (!angle_in_arc(ang, start_deg, end_deg)) continue;
            float d = fabsf(dist - R) - hw;
            float cov = clampf(0.5f - d, 0.0f, 1.0f);
            if (cov > 0) put_px_f(c, px, py, color, alpha * cov);
        }
    }
}

/* ------------------------------------------------------------------ */
/* 渐变 / 阴影                                                         */
/* ------------------------------------------------------------------ */

static void gradient_core(DuneCanvas *c, float x, float y, float w, float h,
                          float radius, uint32_t top, uint32_t bottom,
                          bool vertical, float alpha) {
    if (!c || alpha <= 0) return;
    float s = c->scale;
    float X = x * s, Y = y * s, W = w * s, H = h * s, R = radius * s;
    if (W <= 0 || H <= 0) return;
    float halfw = W * 0.5f, halfh = H * 0.5f;
    float cx = X + halfw, cy = Y + halfh;
    if (R > halfw) R = halfw;
    if (R > halfh) R = halfh;
    if (R < 0) R = 0;
    int minx = (int)floorf(X) - 2, maxx = (int)ceilf(X + W) + 2;
    int miny = (int)floorf(Y) - 2, maxy = (int)ceilf(Y + H) + 2;
    if (minx < c->clip[0]) minx = c->clip[0];
    if (miny < c->clip[1]) miny = c->clip[1];
    if (maxx > c->clip[0] + c->clip[2]) maxx = c->clip[0] + c->clip[2];
    if (maxy > c->clip[1] + c->clip[3]) maxy = c->clip[1] + c->clip[3];
    for (int py = miny; py < maxy; py++) {
        float fy = (float)py + 0.5f;
        float t = vertical ? (fy - Y) / H : ((float)minx - X) / W;
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        for (int px = minx; px < maxx; px++) {
            float fx = (float)px + 0.5f;
            if (!vertical) {
                t = (fx - X) / W;
                if (t < 0) t = 0;
                if (t > 1) t = 1;
            }
            float d;
            if (R <= 0.001f) {
                float dx = fabsf(fx - (X + W * 0.5f)) - W * 0.5f;
                float dy = fabsf(fy - (Y + H * 0.5f)) - H * 0.5f;
                d = fmaxf(dx, dy);
            } else {
                float qx = fabsf(fx - cx) - (halfw - R);
                float qy = fabsf(fy - cy) - (halfh - R);
                float ax = fmaxf(qx, 0.0f), ay = fmaxf(qy, 0.0f);
                d = sqrtf(ax * ax + ay * ay) + fminf(fmaxf(qx, qy), 0.0f) - R;
            }
            float cov = clampf(0.5f - d, 0.0f, 1.0f);
            if (cov > 0)
                put_px_f(c, px, py, dc_mix(top, bottom, t), alpha * cov);
        }
    }
}

void dc_gradient(DuneCanvas *c, float x, float y, float w, float h,
                 uint32_t top, uint32_t bottom, bool vertical, float alpha) {
    gradient_core(c, x, y, w, h, 0, top, bottom, vertical, alpha);
}

void dc_gradient_round(DuneCanvas *c, float x, float y, float w, float h,
                       float radius, uint32_t top, uint32_t bottom,
                       bool vertical, float alpha) {
    gradient_core(c, x, y, w, h, radius, top, bottom, vertical, alpha);
}

void dc_shadow(DuneCanvas *c, float x, float y, float w, float h, float radius,
               float blur, uint32_t color, float alpha) {
    if (!c || alpha <= 0) return;
    float s = c->scale;
    float X = x * s, Y = y * s, W = w * s, H = h * s, R = radius * s;
    float sigma = fmaxf(blur * s * 0.5f, 0.75f);
    float halfw = W * 0.5f, halfh = H * 0.5f;
    float cx = X + halfw, cy = Y + halfh;
    if (R > halfw) R = halfw;
    if (R > halfh) R = halfh;
    if (R < 0) R = 0;
    int minx = (int)floorf(X - sigma * 2) - 1;
    int maxx = (int)ceilf(X + W + sigma * 2) + 1;
    int miny = (int)floorf(Y - sigma * 2) - 1;
    int maxy = (int)ceilf(Y + H + sigma * 2) + 1;
    if (minx < c->clip[0]) minx = c->clip[0];
    if (miny < c->clip[1]) miny = c->clip[1];
    if (maxx > c->clip[0] + c->clip[2]) maxx = c->clip[0] + c->clip[2];
    if (maxy > c->clip[1] + c->clip[3]) maxy = c->clip[1] + c->clip[3];
    float inv2s2 = 1.0f / (2.0f * sigma * sigma);
    for (int py = miny; py < maxy; py++) {
        float fy = (float)py + 0.5f;
        for (int px = minx; px < maxx; px++) {
            float fx = (float)px + 0.5f;
            float qx = fabsf(fx - cx) - (halfw - R);
            float qy = fabsf(fy - cy) - (halfh - R);
            float ax = fmaxf(qx, 0.0f), ay = fmaxf(qy, 0.0f);
            float d = sqrtf(ax * ax + ay * ay) + fminf(fmaxf(qx, qy), 0.0f) - R;
            float outside = d > 0 ? d : 0;
            float a = expf(-outside * outside * inv2s2) * alpha;
            if (a > 0.002f) put_px_f(c, px, py, color, a);
        }
    }
}

/* ------------------------------------------------------------------ */
/* 多边形                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    float x;
    int dir;
} PCross;

static int cmp_pcross(const void *a, const void *b) {
    float xa = ((const PCross *)a)->x, xb = ((const PCross *)b)->x;
    return xa < xb ? -1 : (xa > xb ? 1 : 0);
}

void dc_polygon(DuneCanvas *c, const float *pts, int n, uint32_t color,
                float alpha) {
    if (!c || alpha <= 0 || n < 3) return;
    float s = c->scale;
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (int i = 0; i < n; i++) {
        float x = pts[i * 2] * s, y = pts[i * 2 + 1] * s;
        if (x < minx) minx = x;
        if (x > maxx) maxx = x;
        if (y < miny) miny = y;
        if (y > maxy) maxy = y;
    }
    int bx0 = (int)floorf(minx) - 1, bx1 = (int)ceilf(maxx) + 1;
    int by0 = (int)floorf(miny) - 1, by1 = (int)ceilf(maxy) + 1;
    if (bx0 < c->clip[0]) bx0 = c->clip[0];
    if (by0 < c->clip[1]) by0 = c->clip[1];
    if (bx1 > c->clip[0] + c->clip[2]) bx1 = c->clip[0] + c->clip[2];
    if (by1 > c->clip[1] + c->clip[3]) by1 = c->clip[1] + c->clip[3];
    int bw = bx1 - bx0, bh = by1 - by0;
    if (bw <= 0 || bh <= 0) return;
    float *acc = (float *)calloc((size_t)bw * (size_t)bh, sizeof(float));
    if (!acc) return;
    for (int row = 0; row < bh; row++) {
        for (int sub = 0; sub < 4; sub++) {
            float y = (float)(by0 + row) + ((float)sub + 0.5f) * 0.25f;
            PCross *cr = (PCross *)malloc((size_t)n * sizeof(PCross));
            if (!cr) exit(1);
            int nc = 0;
            for (int i = 0; i < n; i++) {
                int j = (i + 1) % n;
                float x0 = pts[i * 2] * s, y0 = pts[i * 2 + 1] * s;
                float x1 = pts[j * 2] * s, y1 = pts[j * 2 + 1] * s;
                if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) {
                    float t = (y - y0) / (y1 - y0);
                    cr[nc].x = x0 + t * (x1 - x0);
                    cr[nc].dir = y1 > y0 ? 1 : -1;
                    nc++;
                }
            }
            if (nc > 1) {
                qsort(cr, (size_t)nc, sizeof(PCross), cmp_pcross);
                int wind = 0;
                float start = 0;
                for (int i = 0; i < nc; i++) {
                    int old = wind;
                    wind += cr[i].dir;
                    if (old == 0 && wind != 0) {
                        start = cr[i].x;
                    } else if (old != 0 && wind == 0) {
                        float xa = start - (float)bx0;
                        float xb = cr[i].x - (float)bx0;
                        if (xb <= 0 || xa >= (float)bw) continue;
                        if (xa < 0) xa = 0;
                        if (xb > (float)bw) xb = (float)bw;
                        int p0 = (int)floorf(xa), p1 = (int)ceilf(xb);
                        if (p0 < 0) p0 = 0;
                        if (p1 > bw) p1 = bw;
                        for (int px = p0; px < p1; px++) {
                            float l = xa > (float)px ? xa : (float)px;
                            float r = xb < (float)(px + 1) ? xb : (float)(px + 1);
                            if (r > l)
                                acc[(size_t)row * (size_t)bw + (size_t)px] +=
                                    (r - l) * 0.25f;
                        }
                    }
                }
            }
            free(cr);
        }
    }
    for (int row = 0; row < bh; row++) {
        for (int col = 0; col < bw; col++) {
            float cov = acc[(size_t)row * (size_t)bw + (size_t)col];
            if (cov > 0.002f) {
                if (cov > 1) cov = 1;
                put_px_f(c, bx0 + col, by0 + row, color, alpha * cov);
            }
        }
    }
    free(acc);
}

void dc_polyline(DuneCanvas *c, const float *pts, int n, float width,
                 uint32_t color, float alpha) {
    if (!c || n < 2) return;
    for (int i = 0; i + 1 < n; i++) {
        dc_line(c, pts[i * 2], pts[i * 2 + 1], pts[i * 2 + 2],
                pts[i * 2 + 3], width, color, alpha);
    }
    float r = width * 0.5f;
    for (int i = 0; i < n; i++)
        dc_circle(c, pts[i * 2], pts[i * 2 + 1], r, color, alpha);
}

/* ------------------------------------------------------------------ */
/* 裁剪                                                                */
/* ------------------------------------------------------------------ */

void dc_clip_push(DuneCanvas *c, float x, float y, float w, float h) {
    if (!c) return;
    int nx = (int)floorf(x * c->scale);
    int ny = (int)floorf(y * c->scale);
    int nw = (int)ceilf((x + w) * c->scale) - nx;
    int nh = (int)ceilf((y + h) * c->scale) - ny;
    int x0 = c->clip[0] > nx ? c->clip[0] : nx;
    int y0 = c->clip[1] > ny ? c->clip[1] : ny;
    int x1 = c->clip[0] + c->clip[2];
    int y1 = c->clip[1] + c->clip[3];
    int nx1 = nx + nw, ny1 = ny + nh;
    if (nx1 < x1) x1 = nx1;
    if (ny1 < y1) y1 = ny1;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    if (c->clip_depth < 15) {
        memcpy(c->clip_stack[c->clip_depth], c->clip, sizeof(c->clip));
        c->clip_depth++;
    }
    c->clip[0] = x0;
    c->clip[1] = y0;
    c->clip[2] = x1 - x0;
    c->clip[3] = y1 - y0;
}

void dc_clip_pop(DuneCanvas *c) {
    if (!c || c->clip_depth <= 0) return;
    c->clip_depth--;
    memcpy(c->clip, c->clip_stack[c->clip_depth], sizeof(c->clip));
}

void dc_clip_reset(DuneCanvas *c) {
    if (!c) return;
    c->clip[0] = 0;
    c->clip[1] = 0;
    c->clip[2] = c->w;
    c->clip[3] = c->h;
    c->clip_depth = 0;
}

/* ------------------------------------------------------------------ */
/* 字体与文字                                                          */
/* ------------------------------------------------------------------ */

static DuneFont *g_font = NULL;
static char g_font_path[1024] = "";

static int utf8_next(const unsigned char *s, size_t len, size_t *i, int *cp) {
    if (*i >= len) return 0;
    unsigned char c = s[*i];
    int n = 0;
    int v = 0;
    if (c < 0x80) {
        *cp = c;
        *i += 1;
        return 1;
    } else if ((c & 0xE0) == 0xC0) {
        n = 2;
        v = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
        n = 3;
        v = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
        n = 4;
        v = c & 0x07;
    } else {
        *cp = 0xFFFD;
        *i += 1;
        return 1;
    }
    if (*i + (size_t)n > len) {
        *cp = 0xFFFD;
        *i = len;
        return 1;
    }
    for (int k = 1; k < n; k++) {
        unsigned char cc = s[*i + (size_t)k];
        if ((cc & 0xC0) != 0x80) {
            *cp = 0xFFFD;
            *i += 1;
            return 1;
        }
        v = (v << 6) | (cc & 0x3F);
    }
    *cp = v;
    *i += (size_t)n;
    return n;
}

bool dc_font_init(const char *regular_path, const char *bold_path) {
    (void)bold_path;
    if (g_font) {
        df_cache_flush();
        df_close(g_font);
        g_font = NULL;
    }
    const char *candidates[10];
    int n = 0;
    char envbuf[1024];
    const char *env = getenv("DUNE_FONT");
    if (env && *env) candidates[n++] = env;
    if (regular_path && *regular_path) candidates[n++] = regular_path;
    candidates[n++] = "/System/Library/Fonts/Supplemental/Arial Unicode.ttf";
    candidates[n++] = "/System/Library/Fonts/Hiragino Sans GB.ttc";
    candidates[n++] = "/System/Library/Fonts/STHeiti Light.ttc";
    candidates[n++] = "/Library/Fonts/Arial Unicode.ttf";
    candidates[n++] = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc";
    candidates[n++] = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    candidates[n++] = "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf";
    for (int i = 0; i < n; i++) {
        DuneFont *f = df_open(candidates[i], 0);
        if (f && df_valid(f)) {
            g_font = f;
            snprintf(g_font_path, sizeof(g_font_path), "%s", candidates[i]);
            (void)envbuf;
            return true;
        }
        if (f) df_close(f);
    }
    g_font_path[0] = '\0';
    return false;
}

void dc_font_shutdown(void) {
    if (g_font) {
        df_cache_flush();
        df_close(g_font);
        g_font = NULL;
    }
    g_font_path[0] = '\0';
}

const char *dc_font_path(void) { return g_font_path; }
bool dc_font_ready(void) { return g_font != NULL; }

static void draw_fallback_glyph(DuneCanvas *c, float x, float y, float size,
                                uint32_t color, float alpha) {
    dc_stroke_round_rect(c, x + 1, y + size * 0.12f, size * 0.55f,
                         size * 0.72f, 2, 1, color, alpha * 0.6f);
}

static int fallback_cp(int cp) {
    if (cp == 0x2013 || cp == 0x2014 || cp == 0x2015) return 0x2014;
    if (cp == 0x2010 || cp == 0x2011 || cp == 0x2012) return '-';
    if (cp == 0x2212) return '-';
    if (cp == 0x00A0) return ' ';
    if (cp >= 0x200B && cp <= 0x200D) return -1;
    if (cp == 0xFE0F || cp == 0xFE0E) return -1;
    return cp;
}

float dc_text(DuneCanvas *c, const char *utf8, float x, float y, float size,
              uint32_t color, float alpha, bool bold) {
    if (!c || !utf8 || !*utf8 || size <= 0) return 0;
    if (!g_font) {
        float pen = x;
        size_t i = 0, len = strlen(utf8);
        while (i < len) {
            int cp;
            utf8_next((const unsigned char *)utf8, len, &i, &cp);
            if (cp == '\n') break;
            draw_fallback_glyph(c, pen, y, size, color, alpha);
            pen += size * 0.65f;
        }
        return pen - x;
    }
    float s = c->scale;
    float px_size = size * s;
    float baseline = (y + df_ascent(g_font, px_size) / s) * s;
    float pen = x * s;
    float start = pen;
    size_t i = 0, len = strlen(utf8);
    while (i < len) {
        int cp;
        utf8_next((const unsigned char *)utf8, len, &i, &cp);
        if (cp == '\n' || cp == '\r') continue;
        int gid = df_glyph_index(g_font, cp);
        if (gid <= 0 && cp != ' ') {
            int fb = fallback_cp(cp);
            if (fb < 0) continue;
            cp = fb;
            gid = df_glyph_index(g_font, cp);
        }
        if (gid <= 0 && cp != ' ') {
            gid = df_glyph_index(g_font, '?');
        }
        if (cp == ' ') {
            pen += df_advance(g_font, gid, px_size);
            continue;
        }
        const DuneGlyphMask *m = df_mask(g_font, gid, px_size, bold);
        if (!m) continue;
        if (m->w > 0 && m->h > 0 && m->mask) {
            int gx = (int)lroundf(pen) + m->bx;
            int gy = (int)lroundf(baseline) + m->by;
            int cx0 = gx, cy0 = gy;
            int cx1 = gx + m->w, cy1 = gy + m->h;
            if (cx0 < c->clip[0]) cx0 = c->clip[0];
            if (cy0 < c->clip[1]) cy0 = c->clip[1];
            if (cx1 > c->clip[0] + c->clip[2]) cx1 = c->clip[0] + c->clip[2];
            if (cy1 > c->clip[1] + c->clip[3]) cy1 = c->clip[1] + c->clip[3];
            for (int py = cy0; py < cy1; py++) {
                int my = py - gy;
                for (int px = cx0; px < cx1; px++) {
                    int mx = px - gx;
                    unsigned char cov = m->mask[(size_t)my * (size_t)m->w +
                                                (size_t)mx];
                    if (cov)
                        put_px(c, px, py, color,
                               (int)((float)cov * alpha));
                }
            }
        }
        pen += (float)m->advance;
    }
    return (pen - start) / s;
}

float dc_text_width(const char *utf8, float size, bool bold) {
    if (!utf8 || size <= 0) return 0;
    if (!g_font) return (float)strlen(utf8) * size * 0.65f;
    float pen = 0;
    size_t i = 0, len = strlen(utf8);
    while (i < len) {
        int cp;
        utf8_next((const unsigned char *)utf8, len, &i, &cp);
        if (cp == '\n' || cp == '\r') continue;
        int gid = df_glyph_index(g_font, cp);
        if (gid <= 0 && cp != ' ') {
            int fb = fallback_cp(cp);
            if (fb < 0) continue;
            cp = fb;
            gid = df_glyph_index(g_font, cp);
        }
        if (gid <= 0 && cp != ' ') gid = df_glyph_index(g_font, '?');
        const DuneGlyphMask *m = df_mask(g_font, gid, size, bold);
        pen += m ? (float)m->advance : size * 0.5f;
    }
    return pen;
}

float dc_text_height(float size) {
    if (!g_font) return size * 1.2f;
    return (df_ascent(g_font, size) + df_descent(g_font, size) +
            df_line_gap(g_font, size));
}

/* ------------------------------------------------------------------ */
/* 段落排版：按宽度换行，CJK 可任意断行                                  */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *start;
    size_t len;
} TextToken;

static float token_width(const char *s, size_t n, float size, bool bold) {
    char buf[256];
    if (n < sizeof(buf)) {
        memcpy(buf, s, n);
        buf[n] = '\0';
        return dc_text_width(buf, size, bold);
    }
    char *tmp = (char *)malloc(n + 1);
    if (!tmp) return 0;
    memcpy(tmp, s, n);
    tmp[n] = '\0';
    float w = dc_text_width(tmp, size, bold);
    free(tmp);
    return w;
}

typedef struct {
    const char *p;
    size_t len;
    float width;
    bool space;
    bool newline;
} ParaToken;

static bool cp_is_cjk_break(int cp) {
    if (cp >= 0x3040 && cp <= 0x30FF) return true;
    if (cp >= 0x3400 && cp <= 0x4DBF) return true;
    if (cp >= 0x4E00 && cp <= 0x9FFF) return true;
    if (cp >= 0xF900 && cp <= 0xFAFF) return true;
    if (cp >= 0x20000 && cp <= 0x2FA1F) return true;
    if (cp >= 0x3000 && cp <= 0x303F) return true;
    if (cp >= 0xFF00 && cp <= 0xFFEF) return true;
    if (cp >= 0x2010 && cp <= 0x2027) return true;
    return false;
}

static void draw_text_n(DuneCanvas *c, const char *s, size_t len, float x,
                        float y, float size, uint32_t color, float alpha,
                        bool bold) {
    char stack[512];
    char *buf = stack;
    if (len + 1 > sizeof(stack)) {
        buf = (char *)malloc(len + 1);
        if (!buf) return;
    }
    memcpy(buf, s, len);
    buf[len] = '\0';
    dc_text(c, buf, x, y, size, color, alpha, bold);
    if (buf != stack) free(buf);
}

float dc_paragraph(DuneCanvas *c, const char *utf8, float x, float y, float w,
                   float size, float line_height, uint32_t color, float alpha,
                   bool bold) {
    if (!utf8 || !*utf8 || size <= 0) return 0;
    if (line_height <= 0) line_height = size * 1.45f;
    size_t len = strlen(utf8);
    ParaToken *tokens =
        (ParaToken *)malloc((size_t)(len + 1) * sizeof(ParaToken));
    if (!tokens) return 0;
    int nt = 0;
    size_t i = 0;
    while (i < len) {
        size_t start = i;
        int cp = 0;
        size_t next = i;
        utf8_next((const unsigned char *)utf8, len, &next, &cp);
        size_t clen = next - i;
        if (cp == '\n' || cp == '\r') {
            i = next;
            if (cp == '\r' && i < len && utf8[i] == '\n') i++;
            tokens[nt].p = utf8 + start;
            tokens[nt].len = 1;
            tokens[nt].width = 0;
            tokens[nt].space = false;
            tokens[nt].newline = true;
            nt++;
            continue;
        }
        if (cp == ' ' || cp == '\t') {
            while (i < len && (utf8[i] == ' ' || utf8[i] == '\t')) i++;
            tokens[nt].p = utf8 + start;
            tokens[nt].len = i - start;
            tokens[nt].width = token_width(utf8 + start, i - start, size, bold);
            tokens[nt].space = true;
            tokens[nt].newline = false;
            nt++;
            continue;
        }
        if (cp_is_cjk_break(cp)) {
            i = next;
            tokens[nt].p = utf8 + start;
            tokens[nt].len = clen;
            tokens[nt].width = token_width(utf8 + start, clen, size, bold);
            tokens[nt].space = false;
            tokens[nt].newline = false;
            nt++;
            continue;
        }
        /* 拉丁单词或其他文字：一直收到空白、换行或 CJK 字符。 */
        i = next;
        while (i < len) {
            int cp2 = 0;
            size_t nx2 = i;
            utf8_next((const unsigned char *)utf8, len, &nx2, &cp2);
            if (cp2 == ' ' || cp2 == '\t' || cp2 == '\n' || cp2 == '\r' ||
                cp_is_cjk_break(cp2))
                break;
            i = nx2;
        }
        tokens[nt].p = utf8 + start;
        tokens[nt].len = i - start;
        tokens[nt].width = token_width(utf8 + start, i - start, size, bold);
        tokens[nt].space = false;
        tokens[nt].newline = false;
        nt++;
    }

    float line_x = x;
    float cy = y;
    float line_used = 0;
    bool line_started = false;
    bool pending_space = false;
    int lines = 1;
    for (int k = 0; k < nt; k++) {
        ParaToken *t = &tokens[k];
        if (t->newline) {
            if (line_started) {
                cy += line_height;
                lines++;
            }
            line_used = 0;
            line_started = false;
            pending_space = false;
            continue;
        }
        if (t->space) {
            if (line_started) pending_space = true;
            continue;
        }
        float space_w = 0;
        if (pending_space) {
            space_w = size * 0.32f;
        }
        if (line_started && line_used + space_w + t->width > w + 0.5f) {
            cy += line_height;
            lines++;
            line_used = 0;
            line_started = false;
            pending_space = false;
            space_w = 0;
        }
        if (pending_space && line_started) line_used += space_w;
        if (!line_started) line_used = 0;
        draw_text_n(c, t->p, t->len, line_x + line_used, cy, size, color, alpha,
                    bold);
        line_used += t->width;
        line_started = true;
        pending_space = false;
    }
    free(tokens);
    return (float)lines * line_height;
}

float dc_paragraph_height(const char *utf8, float w, float size,
                          float line_height, bool bold) {
    if (!utf8 || size <= 0) return 0;
    DuneCanvas *c = dc_new(1, 1, 1);
    if (!c) return 0;
    c->clip[2] = 0;
    c->clip[3] = 0;
    float h = dc_paragraph(c, utf8, 0, 0, w, size, line_height, 0, 0, bold);
    dc_free(c);
    return h;
}

/* ------------------------------------------------------------------ */
/* 图片                                                                */
/* ------------------------------------------------------------------ */

typedef struct ImageCacheEntry {
    struct ImageCacheEntry *next;
    char *path;
    DuneBitmap *bmp;
} ImageCacheEntry;

static ImageCacheEntry *g_images = NULL;

static DuneBitmap *image_get(const char *path) {
    for (ImageCacheEntry *e = g_images; e; e = e->next) {
        if (strcmp(e->path, path) == 0) return e->bmp;
    }
    DuneBitmap *b = dune_image_load(path);
    if (!b) return NULL;
    ImageCacheEntry *e = (ImageCacheEntry *)calloc(1, sizeof(*e));
    if (!e) {
        dune_image_free(b);
        return NULL;
    }
    e->path = strdup(path);
    e->bmp = b;
    e->next = g_images;
    g_images = e;
    return b;
}

bool dc_image_size(const char *path, int *w, int *h) {
    if (!path) return false;
    DuneBitmap *b = image_get(path);
    if (!b) return false;
    if (w) *w = b->w;
    if (h) *h = b->h;
    return true;
}

void dc_image(DuneCanvas *c, const char *path, float x, float y, float w,
              float h, float alpha) {
    if (!c || !path || alpha <= 0 || w <= 0 || h <= 0) return;
    DuneBitmap *b = image_get(path);
    if (!b || b->w <= 0 || b->h <= 0 || !b->px) {
        dc_rect(c, x, y, w, h, 0x222222, alpha);
        dc_line(c, x, y, x + w, y + h, 1, 0x444444, alpha);
        dc_line(c, x + w, y, x, y + h, 1, 0x444444, alpha);
        return;
    }
    float s = c->scale;
    float X = x * s, Y = y * s, W = w * s, H = h * s;
    int minx = (int)floorf(X), maxx = (int)ceilf(X + W);
    int miny = (int)floorf(Y), maxy = (int)ceilf(Y + H);
    if (minx < c->clip[0]) minx = c->clip[0];
    if (miny < c->clip[1]) miny = c->clip[1];
    if (maxx > c->clip[0] + c->clip[2]) maxx = c->clip[0] + c->clip[2];
    if (maxy > c->clip[1] + c->clip[3]) maxy = c->clip[1] + c->clip[3];
    for (int py = miny; py < maxy; py++) {
        float fy = ((float)py + 0.5f - Y) / H;
        float sy = fy * (float)(b->h - 1);
        if (!isfinite(sy)) sy = 0;
        int y0 = (int)floorf(sy);
        int y1 = y0 + 1;
        float ty = sy - (float)y0;
        if (y0 < 0) y0 = 0;
        if (y0 >= b->h) y0 = b->h - 1;
        if (y1 < 0) y1 = 0;
        if (y1 >= b->h) y1 = b->h - 1;
        for (int px = minx; px < maxx; px++) {
            float fx = ((float)px + 0.5f - X) / W;
            float sx = fx * (float)(b->w - 1);
            if (!isfinite(sx)) sx = 0;
            int x0 = (int)floorf(sx);
            int x1 = x0 + 1;
            float tx = sx - (float)x0;
            if (x0 < 0) x0 = 0;
            if (x0 >= b->w) x0 = b->w - 1;
            if (x1 < 0) x1 = 0;
            if (x1 >= b->w) x1 = b->w - 1;
            uint32_t c00 = b->px[(size_t)y0 * (size_t)b->w + (size_t)x0];
            uint32_t c10 = b->px[(size_t)y0 * (size_t)b->w + (size_t)x1];
            uint32_t c01 = b->px[(size_t)y1 * (size_t)b->w + (size_t)x0];
            uint32_t c11 = b->px[(size_t)y1 * (size_t)b->w + (size_t)x1];
            uint32_t top = 0, bot = 0;
            int rr = (int)((1 - tx) * (float)((c00 >> 16) & 0xFF) +
                           tx * (float)((c10 >> 16) & 0xFF));
            int gg = (int)((1 - tx) * (float)((c00 >> 8) & 0xFF) +
                           tx * (float)((c10 >> 8) & 0xFF));
            int bb = (int)((1 - tx) * (float)(c00 & 0xFF) +
                           tx * (float)(c10 & 0xFF));
            int aa = (int)((1 - tx) * (float)((c00 >> 24) & 0xFF) +
                           tx * (float)((c10 >> 24) & 0xFF));
            top = ((uint32_t)aa << 24) | ((uint32_t)rr << 16) |
                  ((uint32_t)gg << 8) | (uint32_t)bb;
            rr = (int)((1 - tx) * (float)((c01 >> 16) & 0xFF) +
                       tx * (float)((c11 >> 16) & 0xFF));
            gg = (int)((1 - tx) * (float)((c01 >> 8) & 0xFF) +
                       tx * (float)((c11 >> 8) & 0xFF));
            bb = (int)((1 - tx) * (float)(c01 & 0xFF) +
                       tx * (float)(c11 & 0xFF));
            aa = (int)((1 - tx) * (float)((c01 >> 24) & 0xFF) +
                       tx * (float)((c11 >> 24) & 0xFF));
            bot = ((uint32_t)aa << 24) | ((uint32_t)rr << 16) |
                  ((uint32_t)gg << 8) | (uint32_t)bb;
            int fr = (int)((1 - ty) * (float)((top >> 16) & 0xFF) +
                           ty * (float)((bot >> 16) & 0xFF));
            int fg = (int)((1 - ty) * (float)((top >> 8) & 0xFF) +
                           ty * (float)((bot >> 8) & 0xFF));
            int fb = (int)((1 - ty) * (float)(top & 0xFF) +
                           ty * (float)(bot & 0xFF));
            int fa = (int)((1 - ty) * (float)((top >> 24) & 0xFF) +
                           ty * (float)((bot >> 24) & 0xFF));
            uint32_t col = ((uint32_t)fa << 24) | ((uint32_t)fr << 16) |
                           ((uint32_t)fg << 8) | (uint32_t)fb;
            put_rgba(c, px, py, col, alpha);
        }
    }
}

void dc_blit(DuneCanvas *dst, const DuneCanvas *src, float x, float y, float w,
             float h, float alpha) {
    if (!dst || !src || alpha <= 0 || w <= 0 || h <= 0) return;
    float s = dst->scale;
    float X = x * s, Y = y * s, W = w * s, H = h * s;
    if (fabsf(W - (float)src->w) < 0.51f &&
        fabsf(H - (float)src->h) < 0.51f && alpha >= 0.999f) {
        int ix = (int)lroundf(X), iy = (int)lroundf(Y);
        int x0 = ix, y0 = iy;
        int x1 = ix + src->w, y1 = iy + src->h;
        int cx0 = x0 > dst->clip[0] ? x0 : dst->clip[0];
        int cy0 = y0 > dst->clip[1] ? y0 : dst->clip[1];
        int cx1 = x1 < dst->clip[0] + dst->clip[2] ? x1
                                                   : dst->clip[0] + dst->clip[2];
        int cy1 = y1 < dst->clip[1] + dst->clip[3] ? y1
                                                   : dst->clip[1] + dst->clip[3];
        if (cx1 > cx0 && cy1 > cy0) {
            for (int py = cy0; py < cy1; py++) {
                const uint32_t *sp =
                    src->pixels + (size_t)(py - y0) * (size_t)src->w +
                    (size_t)(cx0 - x0);
                uint32_t *dp =
                    dst->pixels + (size_t)py * (size_t)dst->w + (size_t)cx0;
                memcpy(dp, sp, (size_t)(cx1 - cx0) * sizeof(uint32_t));
            }
            return;
        }
    }
    int minx = (int)floorf(X), maxx = (int)ceilf(X + W);
    int miny = (int)floorf(Y), maxy = (int)ceilf(Y + H);
    if (minx < dst->clip[0]) minx = dst->clip[0];
    if (miny < dst->clip[1]) miny = dst->clip[1];
    if (maxx > dst->clip[0] + dst->clip[2]) maxx = dst->clip[0] + dst->clip[2];
    if (maxy > dst->clip[1] + dst->clip[3]) maxy = dst->clip[1] + dst->clip[3];
    for (int py = miny; py < maxy; py++) {
        float fy = ((float)py + 0.5f - Y) / H;
        float sy = fy * (float)(src->h - 1);
        int y0 = (int)floorf(sy);
        int y1 = y0 + 1;
        float ty = sy - (float)y0;
        if (y0 < 0) y0 = 0;
        if (y1 >= src->h) y1 = src->h - 1;
        if (y0 >= src->h) y0 = src->h - 1;
        for (int px = minx; px < maxx; px++) {
            float fx = ((float)px + 0.5f - X) / W;
            float sx = fx * (float)(src->w - 1);
            int x0 = (int)floorf(sx);
            int x1 = x0 + 1;
            float tx = sx - (float)x0;
            if (x0 < 0) x0 = 0;
            if (x1 >= src->w) x1 = src->w - 1;
            if (x0 >= src->w) x0 = src->w - 1;
            uint32_t c00 = src->pixels[(size_t)y0 * (size_t)src->w + (size_t)x0];
            uint32_t c10 = src->pixels[(size_t)y0 * (size_t)src->w + (size_t)x1];
            uint32_t c01 = src->pixels[(size_t)y1 * (size_t)src->w + (size_t)x0];
            uint32_t c11 = src->pixels[(size_t)y1 * (size_t)src->w + (size_t)x1];
            int rr = (int)((1 - tx) * (float)((c00 >> 16) & 0xFF) +
                           tx * (float)((c10 >> 16) & 0xFF));
            int gg = (int)((1 - tx) * (float)((c00 >> 8) & 0xFF) +
                           tx * (float)((c10 >> 8) & 0xFF));
            int bb = (int)((1 - tx) * (float)(c00 & 0xFF) +
                           tx * (float)(c10 & 0xFF));
            int aa = (int)((1 - tx) * (float)((c00 >> 24) & 0xFF) +
                           tx * (float)((c10 >> 24) & 0xFF));
            uint32_t top = ((uint32_t)aa << 24) | ((uint32_t)rr << 16) |
                           ((uint32_t)gg << 8) | (uint32_t)bb;
            rr = (int)((1 - tx) * (float)((c01 >> 16) & 0xFF) +
                       tx * (float)((c11 >> 16) & 0xFF));
            gg = (int)((1 - tx) * (float)((c01 >> 8) & 0xFF) +
                       tx * (float)((c11 >> 8) & 0xFF));
            bb = (int)((1 - tx) * (float)(c01 & 0xFF) +
                       tx * (float)(c11 & 0xFF));
            aa = (int)((1 - tx) * (float)((c01 >> 24) & 0xFF) +
                       tx * (float)((c11 >> 24) & 0xFF));
            uint32_t bot = ((uint32_t)aa << 24) | ((uint32_t)rr << 16) |
                           ((uint32_t)gg << 8) | (uint32_t)bb;
            int fr = (int)((1 - ty) * (float)((top >> 16) & 0xFF) +
                           ty * (float)((bot >> 16) & 0xFF));
            int fg = (int)((1 - ty) * (float)((top >> 8) & 0xFF) +
                           ty * (float)((bot >> 8) & 0xFF));
            int fb = (int)((1 - ty) * (float)(top & 0xFF) +
                           ty * (float)(bot & 0xFF));
            int fa = (int)((1 - ty) * (float)((top >> 24) & 0xFF) +
                           ty * (float)((bot >> 24) & 0xFF));
            uint32_t col = ((uint32_t)fa << 24) | ((uint32_t)fr << 16) |
                           ((uint32_t)fg << 8) | (uint32_t)fb;
            put_rgba(dst, px, py, col, alpha);
        }
    }
}

static void icon_line(DuneCanvas *c, float x, float y, float s, float x1,
                      float y1, float x2, float y2, float width,
                      uint32_t color, float alpha) {
    dc_line(c, x + x1 * s, y + y1 * s, x + x2 * s, y + y2 * s, width, color,
            alpha);
}

bool dc_icon_known(const char *name) {
    static const char *const names[] = {
        "back",    "forward", "reload",  "grid",   "globe",  "plus",
        "minus",   "close",   "search",  "home",   "info",   "check",
        "play",    "pause",   "sun",     "moon",   "menu",   "chevron_right",
        "chevron_down", "arrow_up", "arrow_down", "dot", "link", "spark",
        "layers",  "terminal"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (strcmp(names[i], name) == 0) return true;
    return false;
}

void dc_icon(DuneCanvas *c, const char *name, float x, float y, float s,
             uint32_t color, float alpha) {
    if (!name || s <= 0) return;
    float w = fmaxf(s * 0.085f, 1.0f);
    if (strcmp(name, "back") == 0) {
        icon_line(c, x, y, s, 0.62f, 0.18f, 0.30f, 0.50f, w, color, alpha);
        icon_line(c, x, y, s, 0.30f, 0.50f, 0.62f, 0.82f, w, color, alpha);
    } else if (strcmp(name, "forward") == 0) {
        icon_line(c, x, y, s, 0.38f, 0.18f, 0.70f, 0.50f, w, color, alpha);
        icon_line(c, x, y, s, 0.70f, 0.50f, 0.38f, 0.82f, w, color, alpha);
    } else if (strcmp(name, "reload") == 0) {
        dc_arc(c, x + s * 0.5f, y + s * 0.5f, s * 0.32f, -55, 230, w, color,
                alpha);
        float tri[] = {x + s * 0.70f, y + s * 0.08f, x + s * 0.88f,
                       y + s * 0.18f, x + s * 0.68f, y + s * 0.30f};
        dc_polygon(c, tri, 3, color, alpha);
    } else if (strcmp(name, "grid") == 0) {
        float q = s * 0.30f;
        float g = s * 0.08f;
        dc_round_rect(c, x + s * 0.1f, y + s * 0.1f, q, q, 2, color, alpha);
        dc_round_rect(c, x + s * 0.1f + q + g, y + s * 0.1f, q, q, 2, color,
                       alpha);
        dc_round_rect(c, x + s * 0.1f, y + s * 0.1f + q + g, q, q, 2, color,
                       alpha);
        dc_round_rect(c, x + s * 0.1f + q + g, y + s * 0.1f + q + g, q, q, 2,
                       color, alpha);
    } else if (strcmp(name, "globe") == 0) {
        dc_ring(c, x + s * 0.5f, y + s * 0.5f, s * 0.34f, w, color, alpha);
        icon_line(c, x, y, s, 0.16f, 0.5f, 0.84f, 0.5f, w * 0.7f, color, alpha);
        icon_line(c, x, y, s, 0.5f, 0.16f, 0.5f, 0.84f, w * 0.7f, color, alpha);
        dc_arc(c, x + s * 0.5f, y + s * 0.5f, s * 0.18f, 90, 270, w * 0.6f,
                color, alpha);
    } else if (strcmp(name, "plus") == 0) {
        icon_line(c, x, y, s, 0.5f, 0.2f, 0.5f, 0.8f, w, color, alpha);
        icon_line(c, x, y, s, 0.2f, 0.5f, 0.8f, 0.5f, w, color, alpha);
    } else if (strcmp(name, "minus") == 0) {
        icon_line(c, x, y, s, 0.2f, 0.5f, 0.8f, 0.5f, w, color, alpha);
    } else if (strcmp(name, "close") == 0) {
        icon_line(c, x, y, s, 0.24f, 0.24f, 0.76f, 0.76f, w, color, alpha);
        icon_line(c, x, y, s, 0.76f, 0.24f, 0.24f, 0.76f, w, color, alpha);
    } else if (strcmp(name, "search") == 0) {
        dc_ring(c, x + s * 0.44f, y + s * 0.44f, s * 0.27f, w, color, alpha);
        icon_line(c, x, y, s, 0.64f, 0.64f, 0.84f, 0.84f, w, color, alpha);
    } else if (strcmp(name, "home") == 0) {
        float roof[] = {x + s * 0.5f, y + s * 0.12f, x + s * 0.9f,
                        y + s * 0.48f, x + s * 0.1f, y + s * 0.48f};
        dc_polygon(c, roof, 3, color, alpha);
        dc_rect(c, x + s * 0.22f, y + s * 0.48f, s * 0.56f, s * 0.4f, color,
                 alpha);
        dc_rect(c, x + s * 0.42f, y + s * 0.62f, s * 0.16f, s * 0.26f, 0x000000,
                 alpha * 0.5f);
    } else if (strcmp(name, "info") == 0) {
        dc_ring(c, x + s * 0.5f, y + s * 0.5f, s * 0.34f, w, color, alpha);
        dc_circle(c, x + s * 0.5f, y + s * 0.3f, s * 0.045f, color, alpha);
        icon_line(c, x, y, s, 0.5f, 0.44f, 0.5f, 0.72f, w, color, alpha);
    } else if (strcmp(name, "check") == 0) {
        float pts[] = {x + s * 0.2f, y + s * 0.52f, x + s * 0.42f,
                       y + s * 0.72f, x + s * 0.8f, y + s * 0.28f};
        dc_polyline(c, pts, 3, w, color, alpha);
    } else if (strcmp(name, "play") == 0) {
        float tri[] = {x + s * 0.32f, y + s * 0.2f, x + s * 0.8f,
                       y + s * 0.5f, x + s * 0.32f, y + s * 0.8f};
        dc_polygon(c, tri, 3, color, alpha);
    } else if (strcmp(name, "pause") == 0) {
        dc_round_rect(c, x + s * 0.28f, y + s * 0.2f, s * 0.14f, s * 0.6f, 2,
                       color, alpha);
        dc_round_rect(c, x + s * 0.58f, y + s * 0.2f, s * 0.14f, s * 0.6f, 2,
                       color, alpha);
    } else if (strcmp(name, "sun") == 0) {
        dc_ring(c, x + s * 0.5f, y + s * 0.5f, s * 0.18f, w, color, alpha);
        for (int i = 0; i < 8; i++) {
            float a = (float)i * 45.0f * 3.14159265f / 180.0f;
            icon_line(c, x, y, s, 0.5f + cosf(a) * 0.28f,
                      0.5f + sinf(a) * 0.28f, 0.5f + cosf(a) * 0.4f,
                      0.5f + sinf(a) * 0.4f, w * 0.8f, color, alpha);
        }
    } else if (strcmp(name, "moon") == 0) {
        dc_circle(c, x + s * 0.46f, y + s * 0.5f, s * 0.3f, color, alpha);
        dc_circle(c, x + s * 0.62f, y + s * 0.38f, s * 0.3f, 0x111218, alpha);
    } else if (strcmp(name, "menu") == 0) {
        icon_line(c, x, y, s, 0.18f, 0.3f, 0.82f, 0.3f, w, color, alpha);
        icon_line(c, x, y, s, 0.18f, 0.5f, 0.82f, 0.5f, w, color, alpha);
        icon_line(c, x, y, s, 0.18f, 0.7f, 0.82f, 0.7f, w, color, alpha);
    } else if (strcmp(name, "chevron_right") == 0) {
        icon_line(c, x, y, s, 0.4f, 0.2f, 0.68f, 0.5f, w, color, alpha);
        icon_line(c, x, y, s, 0.68f, 0.5f, 0.4f, 0.8f, w, color, alpha);
    } else if (strcmp(name, "chevron_down") == 0) {
        icon_line(c, x, y, s, 0.2f, 0.4f, 0.5f, 0.68f, w, color, alpha);
        icon_line(c, x, y, s, 0.5f, 0.68f, 0.8f, 0.4f, w, color, alpha);
    } else if (strcmp(name, "arrow_up") == 0) {
        icon_line(c, x, y, s, 0.5f, 0.82f, 0.5f, 0.2f, w, color, alpha);
        icon_line(c, x, y, s, 0.5f, 0.2f, 0.3f, 0.4f, w, color, alpha);
        icon_line(c, x, y, s, 0.5f, 0.2f, 0.7f, 0.4f, w, color, alpha);
    } else if (strcmp(name, "arrow_down") == 0) {
        icon_line(c, x, y, s, 0.5f, 0.18f, 0.5f, 0.8f, w, color, alpha);
        icon_line(c, x, y, s, 0.5f, 0.8f, 0.3f, 0.6f, w, color, alpha);
        icon_line(c, x, y, s, 0.5f, 0.8f, 0.7f, 0.6f, w, color, alpha);
    } else if (strcmp(name, "dot") == 0) {
        dc_circle(c, x + s * 0.5f, y + s * 0.5f, s * 0.16f, color, alpha);
    } else if (strcmp(name, "link") == 0) {
        dc_ring(c, x + s * 0.36f, y + s * 0.5f, s * 0.2f, w, color, alpha);
        dc_ring(c, x + s * 0.64f, y + s * 0.5f, s * 0.2f, w, color, alpha);
        icon_line(c, x, y, s, 0.36f, 0.5f, 0.64f, 0.5f, w * 0.7f, color, alpha);
    } else if (strcmp(name, "spark") == 0) {
        icon_line(c, x, y, s, 0.5f, 0.12f, 0.5f, 0.88f, w, color, alpha);
        icon_line(c, x, y, s, 0.12f, 0.5f, 0.88f, 0.5f, w, color, alpha);
        icon_line(c, x, y, s, 0.25f, 0.25f, 0.75f, 0.75f, w * 0.7f, color, alpha);
        icon_line(c, x, y, s, 0.75f, 0.25f, 0.25f, 0.75f, w * 0.7f, color, alpha);
    } else if (strcmp(name, "layers") == 0) {
        float a[] = {x + s * 0.5f, y + s * 0.16f, x + s * 0.86f, y + s * 0.36f,
                     x + s * 0.5f, y + s * 0.56f, x + s * 0.14f, y + s * 0.36f};
        dc_polyline(c, a, 4, w * 0.8f, color, alpha);
        icon_line(c, x, y, s, 0.14f, 0.52f, 0.5f, 0.72f, w * 0.8f, color, alpha);
        icon_line(c, x, y, s, 0.5f, 0.72f, 0.86f, 0.52f, w * 0.8f, color, alpha);
        icon_line(c, x, y, s, 0.14f, 0.68f, 0.5f, 0.88f, w * 0.8f, color, alpha);
        icon_line(c, x, y, s, 0.5f, 0.88f, 0.86f, 0.68f, w * 0.8f, color, alpha);
    } else if (strcmp(name, "terminal") == 0) {
        dc_stroke_round_rect(c, x + s * 0.08f, y + s * 0.14f, s * 0.84f,
                              s * 0.72f, s * 0.08f, w, color, alpha);
        icon_line(c, x, y, s, 0.26f, 0.38f, 0.44f, 0.5f, w, color, alpha);
        icon_line(c, x, y, s, 0.44f, 0.5f, 0.26f, 0.62f, w, color, alpha);
        icon_line(c, x, y, s, 0.54f, 0.64f, 0.72f, 0.64f, w, color, alpha);
    }
}

/* ------------------------------------------------------------------ */
/* 导出                                                                */
/* ------------------------------------------------------------------ */

bool dc_write_png(const DuneCanvas *c, const char *path) {
    if (!c) return false;
    return dune_png_write_rgba(path, c->w, c->h, c->pixels);
}

bool dc_write_ppm(const DuneCanvas *c, const char *path) {
    if (!c) return false;
    return dune_ppm_write_rgba(path, c->w, c->h, c->pixels);
}
