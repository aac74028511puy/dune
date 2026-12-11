/*
 * Dune 界面语言 · 软件光栅器
 *
 * 所有绘制都在内存位图上完成，不生成 HTML / CSS / JavaScript，
 * 不调用任何网页排版引擎。坐标以逻辑像素为单位，画布自带缩放因子，
 * 因此在 Retina 屏上可以按 2 倍物理像素渲染而保持文字锐利。
 */
#ifndef DUNE_RENDER_H
#define DUNE_RENDER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct DuneCanvas {
    int w;                  /* 物理像素宽 */
    int h;                  /* 物理像素高 */
    float scale;            /* 1 逻辑像素 = scale 物理像素 */
    uint32_t *pixels;       /* 0xAARRGGBB，直通 alpha */
    int clip[4];            /* 物理像素裁剪：x, y, w, h */
    int clip_stack[16][4];
    int clip_depth;
    bool owns_pixels;
} DuneCanvas;

/* 颜色是 0xRRGGBB；透明度单独传 0..1。 */
#define DC_RGB(r, g, b) \
    ((uint32_t)((((r) & 0xFF) << 16) | (((g) & 0xFF) << 8) | ((b) & 0xFF)))
#define DC_R(c) (((c) >> 16) & 0xFF)
#define DC_G(c) (((c) >> 8) & 0xFF)
#define DC_B(c) ((c) & 0xFF)

DuneCanvas *dc_new(int width, int height, float scale);
void dc_free(DuneCanvas *c);
void dc_resize(DuneCanvas *c, int width, int height);
int dc_logical_width(const DuneCanvas *c);
int dc_logical_height(const DuneCanvas *c);

void dc_clear(DuneCanvas *c, uint32_t color);
void dc_clear_alpha(DuneCanvas *c, uint32_t color, float alpha);
void dc_pixel(DuneCanvas *c, float x, float y, uint32_t color, float alpha);

void dc_rect(DuneCanvas *c, float x, float y, float w, float h,
             uint32_t color, float alpha);
void dc_round_rect(DuneCanvas *c, float x, float y, float w, float h,
                   float radius, uint32_t color, float alpha);
void dc_stroke_round_rect(DuneCanvas *c, float x, float y, float w, float h,
                          float radius, float width, uint32_t color,
                          float alpha);
void dc_circle(DuneCanvas *c, float cx, float cy, float r, uint32_t color,
               float alpha);
void dc_ring(DuneCanvas *c, float cx, float cy, float r, float width,
             uint32_t color, float alpha);
void dc_line(DuneCanvas *c, float x1, float y1, float x2, float y2,
             float width, uint32_t color, float alpha);
void dc_arc(DuneCanvas *c, float cx, float cy, float r, float start_deg,
            float end_deg, float width, uint32_t color, float alpha);
void dc_gradient(DuneCanvas *c, float x, float y, float w, float h,
                 uint32_t top, uint32_t bottom, bool vertical, float alpha);
void dc_gradient_round(DuneCanvas *c, float x, float y, float w, float h,
                       float radius, uint32_t top, uint32_t bottom,
                       bool vertical, float alpha);
void dc_shadow(DuneCanvas *c, float x, float y, float w, float h, float radius,
               float blur, uint32_t color, float alpha);
void dc_polygon(DuneCanvas *c, const float *pts, int npoints, uint32_t color,
                float alpha);
void dc_polyline(DuneCanvas *c, const float *pts, int npoints, float width,
                 uint32_t color, float alpha);

void dc_clip_push(DuneCanvas *c, float x, float y, float w, float h);
void dc_clip_pop(DuneCanvas *c);
void dc_clip_reset(DuneCanvas *c);

uint32_t dc_mix(uint32_t a, uint32_t b, float t);
uint32_t dc_lighten(uint32_t color, float amount);
uint32_t dc_darken(uint32_t color, float amount);
uint32_t dc_alpha_blend(uint32_t under, uint32_t over, float alpha);

/* 文本：返回逻辑像素宽度；size 是逻辑字号。 */
float dc_text(DuneCanvas *c, const char *utf8, float x, float y, float size,
              uint32_t color, float alpha, bool bold);
float dc_text_width(const char *utf8, float size, bool bold);
float dc_text_height(float size);
float dc_paragraph(DuneCanvas *c, const char *utf8, float x, float y, float w,
                   float size, float line_height, uint32_t color, float alpha,
                   bool bold);
float dc_paragraph_height(const char *utf8, float w, float size,
                          float line_height, bool bold);

/* 图片：PNG / PPM / BMP，按路径缓存。 */
void dc_image(DuneCanvas *c, const char *path, float x, float y, float w,
              float h, float alpha);
void dc_icon(DuneCanvas *c, const char *name, float x, float y, float s,
             uint32_t color, float alpha);
bool dc_icon_known(const char *name);
void dc_blit(DuneCanvas *dst, const DuneCanvas *src, float x, float y, float w,
             float h, float alpha);
bool dc_image_size(const char *path, int *w, int *h);

/* PNG 编码。 */
bool dc_write_png(const DuneCanvas *c, const char *path);
bool dc_write_ppm(const DuneCanvas *c, const char *path);

/* 字体初始化：不给路径时按平台自动查找。 */
bool dc_font_init(const char *regular_path, const char *bold_path);
void dc_font_shutdown(void);
const char *dc_font_path(void);
bool dc_font_ready(void);

#endif
