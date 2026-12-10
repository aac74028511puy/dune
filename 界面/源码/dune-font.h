/*
 * Dune 界面语言 · TrueType 字体引擎
 *
 * 直接从 .ttf / .ttc 读取 cmap、loca、glyf、hmtx、hhea 表，
 * 把二次贝塞尔轮廓展平成多边形，再用 4 倍纵向采样的扫描线覆盖率
 * 光栅化成 8 位蒙版。没有 FreeType、没有 CoreText，也没有网络字体。
 */
#ifndef DUNE_FONT_H
#define DUNE_FONT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct DuneFont DuneFont;

typedef struct {
    unsigned char *mask; /* w*h，0..255 覆盖率 */
    int w;
    int h;
    int bx; /* 从笔位到蒙版左边的像素偏移 */
    int by; /* 从基线到蒙版顶边的像素偏移（向上为负） */
    int advance; /* 像素 */
} DuneGlyphMask;

DuneFont *df_open(const char *path, int ttc_index);
void df_close(DuneFont *f);
bool df_valid(const DuneFont *f);

int df_glyph_index(DuneFont *f, int codepoint);
float df_advance(DuneFont *f, int glyph, float pixel_size);
float df_units_per_em(DuneFont *f);
float df_ascent(DuneFont *f, float pixel_size);
float df_descent(DuneFont *f, float pixel_size);
float df_line_gap(DuneFont *f, float pixel_size);
int df_glyph_count(DuneFont *f);

/* 返回的蒙版归字体缓存所有，调用者不要释放。 */
const DuneGlyphMask *df_mask(DuneFont *f, int glyph, float pixel_size,
                             bool bold);

void df_cache_flush(void);
size_t df_cache_bytes(void);

#endif
