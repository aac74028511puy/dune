/*
 * Dune 界面语言 · 运行时
 *
 * 即时模式：程序每帧调用 begin_frame / 绘制函数 / end_frame。
 * 没有节点树、没有模板、没有声明式页面；界面由普通 Dune 语句画出来。
 * 窗口与事件由后端提供：无头后端（截图/测试）或 macOS 原生窗口。
 */
#ifndef DUNE_UI_H
#define DUNE_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "dune-render.h"

typedef struct DuneBackend DuneBackend;

typedef struct {
    float mouse_x;
    float mouse_y;
    bool mouse_down;
    bool mouse_pressed;
    bool mouse_released;
    float wheel;
    char key[32];
    bool shift;
    bool ctrl;
    bool alt;
    bool cmd;
    bool quit;
} DuneInput;

struct DuneBackend {
    void *ctx;
    /* 取这一帧的输入；返回 false 表示后端已退出。 */
    bool (*poll)(DuneBackend *backend, DuneInput *in);
    /* 呈现一帧；负责等待到下一帧的时间片。 */
    void (*present)(DuneBackend *backend, DuneCanvas *canvas);
    /* 页面请求的尺寸 → 后端实际给的尺寸（浏览器会扣掉自己的外壳）。 */
    void (*size_for)(DuneBackend *backend, int req_w, int req_h, int *out_w,
                     int *out_h);
    void (*title)(DuneBackend *backend, const char *title);
    void (*navigate)(DuneBackend *backend, const char *path);
    void (*open_url)(DuneBackend *backend, const char *url);
    void (*log)(DuneBackend *backend, const char *text);
    void (*shutdown)(DuneBackend *backend);
    float scale;
    bool headless;
};

bool dui_init(DuneBackend *backend);
void dui_shutdown(void);
bool dui_ready(void);

bool dui_open_window(const char *title, int w, int h);
void dui_close_window(void);
bool dui_window_open(void);
bool dui_begin_frame(void);
void dui_end_frame(void);
void dui_resize(int logical_w, int logical_h);
void dui_set_title(const char *title);
void dui_set_base_dir(const char *dir);
const char *dui_base_dir(void);
void dui_navigate(const char *path);
void dui_open_url(const char *url);
const char *dui_pending_navigation(void);
void dui_clear_navigation(void);
bool dui_should_close(void);

int dui_width(void);
int dui_height(void);
float dui_mouse_x(void);
float dui_mouse_y(void);
bool dui_mouse_down(void);
bool dui_mouse_pressed(void);
bool dui_mouse_released(void);
float dui_wheel(void);
const char *dui_key(void);
bool dui_mod_shift(void);
bool dui_mod_ctrl(void);
bool dui_mod_alt(void);
bool dui_mod_cmd(void);
int dui_frame_count(void);
float dui_frame_time(void);
double dui_time(void);
void dui_wait(int ms);

bool dui_hover(float x, float y, float w, float h);
bool dui_clicked(float x, float y, float w, float h);
bool dui_pressed(float x, float y, float w, float h);

void dui_clear(uint32_t color);
void dui_rect(float x, float y, float w, float h, uint32_t color, float alpha);
void dui_round_rect(float x, float y, float w, float h, float radius,
                    uint32_t color, float alpha);
void dui_stroke_round_rect(float x, float y, float w, float h, float radius,
                           float width, uint32_t color, float alpha);
void dui_circle(float cx, float cy, float r, uint32_t color, float alpha);
void dui_ring(float cx, float cy, float r, float width, uint32_t color,
              float alpha);
void dui_line(float x1, float y1, float x2, float y2, float width,
              uint32_t color, float alpha);
void dui_arc(float cx, float cy, float r, float start_deg, float end_deg,
             float width, uint32_t color, float alpha);
void dui_gradient(float x, float y, float w, float h, uint32_t top,
                  uint32_t bottom, bool vertical, float alpha);
void dui_gradient_round(float x, float y, float w, float h, float radius,
                        uint32_t top, uint32_t bottom, bool vertical,
                        float alpha);
void dui_shadow(float x, float y, float w, float h, float radius, float blur,
                uint32_t color, float alpha);
void dui_polygon(const float *pts, int n, uint32_t color, float alpha);
void dui_polyline(const float *pts, int n, float width, uint32_t color,
                  float alpha);
void dui_clip(float x, float y, float w, float h);
void dui_unclip(void);

float dui_text(const char *utf8, float x, float y, float size, uint32_t color,
               float alpha, bool bold);
float dui_text_width(const char *utf8, float size, bool bold);
float dui_text_height(float size);
float dui_paragraph(const char *utf8, float x, float y, float w, float size,
                    float line_height, uint32_t color, float alpha, bool bold);
float dui_paragraph_height(const char *utf8, float w, float size,
                           float line_height, bool bold);
void dui_image(const char *path, float x, float y, float w, float h,
               float alpha);
bool dui_image_size(const char *path, int *w, int *h);

void dui_icon(const char *name, float x, float y, float size, uint32_t color,
              float alpha);
bool dui_icon_known(const char *name);

DuneCanvas *dui_canvas(void);
DuneBackend *dui_backend(void);

#endif
