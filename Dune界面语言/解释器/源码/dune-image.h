/*
 * Dune 界面语言 · 位图输入输出
 *
 * 自带 PNG 编码（zlib stored 块）与 PNG 解码（完整 inflate），
 * 另支持 PPM(P6) 与未压缩 BMP。不链接 libpng / libz / ImageIO。
 */
#ifndef DUNE_IMAGE_H
#define DUNE_IMAGE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int w;
    int h;
    uint32_t *px; /* 0xAARRGGBB */
} DuneBitmap;

DuneBitmap *dune_image_load(const char *path);
#ifdef __APPLE__
DuneBitmap *dune_image_load_native(const char *path);
#endif
void dune_image_free(DuneBitmap *b);

bool dune_png_write_rgba(const char *path, int w, int h, const uint32_t *px);
bool dune_ppm_write_rgba(const char *path, int w, int h, const uint32_t *px);

#endif
