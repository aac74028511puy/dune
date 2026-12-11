/*
 * macOS 原生图片解码补充：JPEG / HEIC 等 ImageIO 支持的格式。
 * PNG / PPM / BMP 仍由 dune-image.c 的纯 C 实现处理。
 */
#include "dune-image.h"

#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <CoreGraphics/CoreGraphics.h>

#include <stdlib.h>
#include <string.h>

DuneBitmap *dune_image_load_native(const char *path) {
    if (!path || !*path) return NULL;
    @autoreleasepool {
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(
            kCFAllocatorDefault, (const UInt8 *)path, (CFIndex)strlen(path),
            false);
        if (!url) return NULL;
        CGImageSourceRef src = CGImageSourceCreateWithURL(url, NULL);
        CFRelease(url);
        if (!src) return NULL;
        CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, NULL);
        CFRelease(src);
        if (!img) return NULL;

        size_t w = CGImageGetWidth(img);
        size_t h = CGImageGetHeight(img);
        if (w == 0 || h == 0 || w > 20000 || h > 20000) {
            CGImageRelease(img);
            return NULL;
        }
        uint8_t *rgba = (uint8_t *)calloc(w * h, 4);
        if (!rgba) {
            CGImageRelease(img);
            return NULL;
        }
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        CGContextRef ctx = CGBitmapContextCreate(
            rgba, w, h, 8, w * 4, cs,
            kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(cs);
        if (!ctx) {
            free(rgba);
            CGImageRelease(img);
            return NULL;
        }
        /* 上下文本身按行写入；直接绘制即可得到自上而下的像素。 */
        CGContextDrawImage(ctx, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), img);
        CGContextRelease(ctx);
        CGImageRelease(img);

        uint32_t *px = (uint32_t *)malloc(w * h * 4);
        if (!px) {
            free(rgba);
            return NULL;
        }
        for (size_t i = 0; i < w * h; i++) {
            uint8_t r = rgba[i * 4 + 0];
            uint8_t g = rgba[i * 4 + 1];
            uint8_t b = rgba[i * 4 + 2];
            uint8_t a = rgba[i * 4 + 3];
            px[i] = ((uint32_t)a << 24) | ((uint32_t)r << 16) |
                    ((uint32_t)g << 8) | (uint32_t)b;
        }
        free(rgba);
        DuneBitmap *bmp = (DuneBitmap *)calloc(1, sizeof(*bmp));
        if (!bmp) {
            free(px);
            return NULL;
        }
        bmp->w = (int)w;
        bmp->h = (int)h;
        bmp->px = px;
        return bmp;
    }
}
