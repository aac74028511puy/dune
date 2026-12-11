#include "dune-ui.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    DuneBackend *backend;
    bool ready;
    bool open;
    bool closing;
    bool frame_active;
    DuneCanvas *canvas;
    int frame_count;
    float frame_time;
    double frame_started;
    double last_present;
    DuneInput input;
    DuneInput prev;
    DuneInput prev_raw;
    char base_dir[PATH_MAX];
    char nav[PATH_MAX];
    bool has_nav;
    char title[256];
} UiState;

static UiState g_ui;

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

bool dui_ready(void) { return g_ui.ready; }
DuneBackend *dui_backend(void) { return g_ui.backend; }
DuneCanvas *dui_canvas(void) { return g_ui.canvas; }

bool dui_init(DuneBackend *backend) {
    memset(&g_ui, 0, sizeof(g_ui));
    g_ui.backend = backend;
    g_ui.ready = backend != NULL;
    g_ui.frame_time = 1.0f / 60.0f;
    snprintf(g_ui.base_dir, sizeof(g_ui.base_dir), ".");
    return g_ui.ready;
}

void dui_shutdown(void) {
    if (g_ui.backend && g_ui.backend->shutdown) g_ui.backend->shutdown(g_ui.backend);
    if (g_ui.canvas) dc_free(g_ui.canvas);
    memset(&g_ui, 0, sizeof(g_ui));
}

void dui_set_base_dir(const char *dir) {
    if (!dir || !*dir) {
        snprintf(g_ui.base_dir, sizeof(g_ui.base_dir), ".");
        return;
    }
    snprintf(g_ui.base_dir, sizeof(g_ui.base_dir), "%s", dir);
}

const char *dui_base_dir(void) { return g_ui.base_dir; }

static void resolve_path(const char *path, char *out, size_t cap) {
    if (!path || !*path) {
        snprintf(out, cap, "%s", "");
        return;
    }
    if (path[0] == '/' || g_ui.base_dir[0] == '\0' ||
        strcmp(g_ui.base_dir, ".") == 0) {
        snprintf(out, cap, "%s", path);
        return;
    }
    snprintf(out, cap, "%s/%s", g_ui.base_dir, path);
}

bool dui_open_window(const char *title, int w, int h) {
    if (!g_ui.ready) return false;
    if (w < 64) w = 64;
    if (h < 64) h = 64;
    int ow = w, oh = h;
    if (g_ui.backend->size_for)
        g_ui.backend->size_for(g_ui.backend, w, h, &ow, &oh);
    if (ow < 16) ow = 16;
    if (oh < 16) oh = 16;
    float scale = g_ui.backend->scale > 0 ? g_ui.backend->scale : 1.0f;
    if (g_ui.canvas) dc_free(g_ui.canvas);
    g_ui.canvas = dc_new((int)lroundf((float)ow * scale),
                         (int)lroundf((float)oh * scale), scale);
    if (!g_ui.canvas) return false;
    g_ui.open = true;
    g_ui.closing = false;
    g_ui.frame_count = 0;
    g_ui.frame_active = false;
    if (title) {
        snprintf(g_ui.title, sizeof(g_ui.title), "%s", title);
        if (g_ui.backend->title) g_ui.backend->title(g_ui.backend, title);
    }
    return true;
}

void dui_close_window(void) {
    g_ui.closing = true;
}

bool dui_window_open(void) { return g_ui.open; }
bool dui_should_close(void) { return g_ui.closing || g_ui.has_nav; }

void dui_resize(int logical_w, int logical_h) {
    if (!g_ui.canvas) return;
    if (logical_w < 16) logical_w = 16;
    if (logical_h < 16) logical_h = 16;
    float s = g_ui.canvas->scale;
    dc_resize(g_ui.canvas, (int)lroundf((float)logical_w * s),
              (int)lroundf((float)logical_h * s));
}

bool dui_begin_frame(void) {
    if (!g_ui.ready) return false;
    if (g_ui.closing || g_ui.has_nav) return false;
    if (!g_ui.open) {
        if (!dui_open_window(g_ui.title[0] ? g_ui.title : "Dune 界面", 960,
                             640))
            return false;
    }

    DuneInput in;
    memset(&in, 0, sizeof(in));
    if (g_ui.backend->poll && !g_ui.backend->poll(g_ui.backend, &in)) {
        g_ui.closing = true;
        return false;
    }
    g_ui.prev = g_ui.input;
    DuneInput prev_raw = g_ui.prev_raw;
    g_ui.prev_raw = in;
    in.mouse_pressed =
        in.mouse_pressed || (in.mouse_down && !prev_raw.mouse_down);
    in.mouse_released =
        in.mouse_released || (!in.mouse_down && prev_raw.mouse_down);
    g_ui.input = in;
    g_ui.frame_count++;
    g_ui.frame_active = true;
    g_ui.frame_started = now_seconds();
    return true;
}

void dui_end_frame(void) {
    if (!g_ui.frame_active || !g_ui.canvas) return;
    g_ui.frame_active = false;
    if (g_ui.backend->present) g_ui.backend->present(g_ui.backend, g_ui.canvas);
    double t = now_seconds();
    g_ui.frame_time = (float)(t - g_ui.frame_started);
    if (g_ui.frame_time < 0) g_ui.frame_time = 0;
    g_ui.last_present = t;
}

void dui_set_title(const char *title) {
    if (!title) return;
    snprintf(g_ui.title, sizeof(g_ui.title), "%s", title);
    if (g_ui.backend && g_ui.backend->title) g_ui.backend->title(g_ui.backend, title);
}

void dui_navigate(const char *path) {
    if (!path) return;
    snprintf(g_ui.nav, sizeof(g_ui.nav), "%s", path);
    g_ui.has_nav = true;
    if (g_ui.backend && g_ui.backend->navigate) g_ui.backend->navigate(g_ui.backend, path);
}

void dui_open_url(const char *url) {
    if (!url) return;
    if (g_ui.backend && g_ui.backend->open_url) {
        g_ui.backend->open_url(g_ui.backend, url);
        return;
    }
    fprintf(stderr, "外部链接：%s\n", url);
}

const char *dui_pending_navigation(void) {
    return g_ui.has_nav ? g_ui.nav : NULL;
}

void dui_clear_navigation(void) { g_ui.has_nav = false; }

int dui_width(void) { return g_ui.canvas ? dc_logical_width(g_ui.canvas) : 0; }
int dui_height(void) { return g_ui.canvas ? dc_logical_height(g_ui.canvas) : 0; }
float dui_mouse_x(void) { return g_ui.input.mouse_x; }
float dui_mouse_y(void) { return g_ui.input.mouse_y; }
bool dui_mouse_down(void) { return g_ui.input.mouse_down; }
bool dui_mouse_pressed(void) { return g_ui.input.mouse_pressed; }
bool dui_mouse_released(void) { return g_ui.input.mouse_released; }
float dui_wheel(void) { return g_ui.input.wheel; }
const char *dui_key(void) { return g_ui.input.key; }
bool dui_mod_shift(void) { return g_ui.input.shift; }
bool dui_mod_ctrl(void) { return g_ui.input.ctrl; }
bool dui_mod_alt(void) { return g_ui.input.alt; }
bool dui_mod_cmd(void) { return g_ui.input.cmd; }
int dui_frame_count(void) { return g_ui.frame_count; }
float dui_frame_time(void) { return g_ui.frame_time; }
double dui_time(void) { return now_seconds(); }

void dui_wait(int ms) {
    if (ms <= 0) return;
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

bool dui_hover(float x, float y, float w, float h) {
    float mx = g_ui.input.mouse_x, my = g_ui.input.mouse_y;
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

bool dui_pressed(float x, float y, float w, float h) {
    if (!dui_mouse_pressed()) return false;
    float mx = g_ui.input.mouse_x, my = g_ui.input.mouse_y;
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

bool dui_clicked(float x, float y, float w, float h) {
    if (!dui_mouse_released()) return false;
    float mx = g_ui.input.mouse_x, my = g_ui.input.mouse_y;
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

/* ------------------------------------------------------------------ */
/* 绘制转发                                                            */
/* ------------------------------------------------------------------ */

void dui_clear(uint32_t color) {
    if (g_ui.canvas) dc_clear(g_ui.canvas, color);
}
void dui_rect(float x, float y, float w, float h, uint32_t color,
              float alpha) {
    if (g_ui.canvas) dc_rect(g_ui.canvas, x, y, w, h, color, alpha);
}
void dui_round_rect(float x, float y, float w, float h, float radius,
                    uint32_t color, float alpha) {
    if (g_ui.canvas)
        dc_round_rect(g_ui.canvas, x, y, w, h, radius, color, alpha);
}
void dui_stroke_round_rect(float x, float y, float w, float h, float radius,
                           float width, uint32_t color, float alpha) {
    if (g_ui.canvas)
        dc_stroke_round_rect(g_ui.canvas, x, y, w, h, radius, width, color,
                             alpha);
}
void dui_circle(float cx, float cy, float r, uint32_t color, float alpha) {
    if (g_ui.canvas) dc_circle(g_ui.canvas, cx, cy, r, color, alpha);
}
void dui_ring(float cx, float cy, float r, float width, uint32_t color,
              float alpha) {
    if (g_ui.canvas) dc_ring(g_ui.canvas, cx, cy, r, width, color, alpha);
}
void dui_line(float x1, float y1, float x2, float y2, float width,
              uint32_t color, float alpha) {
    if (g_ui.canvas)
        dc_line(g_ui.canvas, x1, y1, x2, y2, width, color, alpha);
}
void dui_arc(float cx, float cy, float r, float start_deg, float end_deg,
             float width, uint32_t color, float alpha) {
    if (g_ui.canvas)
        dc_arc(g_ui.canvas, cx, cy, r, start_deg, end_deg, width, color, alpha);
}
void dui_gradient(float x, float y, float w, float h, uint32_t top,
                  uint32_t bottom, bool vertical, float alpha) {
    if (g_ui.canvas)
        dc_gradient(g_ui.canvas, x, y, w, h, top, bottom, vertical, alpha);
}
void dui_gradient_round(float x, float y, float w, float h, float radius,
                        uint32_t top, uint32_t bottom, bool vertical,
                        float alpha) {
    if (g_ui.canvas)
        dc_gradient_round(g_ui.canvas, x, y, w, h, radius, top, bottom,
                          vertical, alpha);
}
void dui_shadow(float x, float y, float w, float h, float radius, float blur,
                uint32_t color, float alpha) {
    if (g_ui.canvas)
        dc_shadow(g_ui.canvas, x, y, w, h, radius, blur, color, alpha);
}
void dui_polygon(const float *pts, int n, uint32_t color, float alpha) {
    if (g_ui.canvas) dc_polygon(g_ui.canvas, pts, n, color, alpha);
}
void dui_polyline(const float *pts, int n, float width, uint32_t color,
                  float alpha) {
    if (g_ui.canvas) dc_polyline(g_ui.canvas, pts, n, width, color, alpha);
}
void dui_clip(float x, float y, float w, float h) {
    if (g_ui.canvas) dc_clip_push(g_ui.canvas, x, y, w, h);
}
void dui_unclip(void) {
    if (g_ui.canvas) dc_clip_pop(g_ui.canvas);
}

float dui_text(const char *utf8, float x, float y, float size, uint32_t color,
               float alpha, bool bold) {
    if (!g_ui.canvas) return 0;
    return dc_text(g_ui.canvas, utf8, x, y, size, color, alpha, bold);
}
float dui_text_width(const char *utf8, float size, bool bold) {
    return dc_text_width(utf8, size, bold);
}
float dui_text_height(float size) { return dc_text_height(size); }
float dui_paragraph(const char *utf8, float x, float y, float w, float size,
                    float line_height, uint32_t color, float alpha,
                    bool bold) {
    if (!g_ui.canvas) return 0;
    return dc_paragraph(g_ui.canvas, utf8, x, y, w, size, line_height, color,
                        alpha, bold);
}
float dui_paragraph_height(const char *utf8, float w, float size,
                           float line_height, bool bold) {
    return dc_paragraph_height(utf8, w, size, line_height, bold);
}

void dui_image(const char *path, float x, float y, float w, float h,
               float alpha) {
    if (!g_ui.canvas || !path) return;
    char full[PATH_MAX];
    resolve_path(path, full, sizeof(full));
    dc_image(g_ui.canvas, full, x, y, w, h, alpha);
}

bool dui_image_size(const char *path, int *w, int *h) {
    char full[PATH_MAX];
    resolve_path(path, full, sizeof(full));
    if (dc_image_size(full, w, h)) return true;
    if (path && path[0] == '/') return false;
    return dc_image_size(path, w, h);
}

/* ------------------------------------------------------------------ */
/* 矢量图标                                                            */
/* ------------------------------------------------------------------ */


bool dui_icon_known(const char *name) { return dc_icon_known(name); }

void dui_icon(const char *name, float x, float y, float s, uint32_t color,
              float alpha) {
    if (g_ui.canvas) dc_icon(g_ui.canvas, name, x, y, s, color, alpha);
}
