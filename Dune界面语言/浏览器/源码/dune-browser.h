/*
 * Dune 自绘浏览器
 *
 * 浏览器外壳本身也是用同一个软件光栅器画出来的：标题栏、地址栏、
 * 页面列表、状态栏都是矩形、圆角、文字与图标。页面是 .dui 程序，
 * 由 dune-ui 运行时逐帧渲染到独立画布，再缩放合成到这里。
 * 没有 HTML/CSS/JS，没有 WebView，没有网络请求。
 */
#ifndef DUNE_BROWSER_H
#define DUNE_BROWSER_H

#include "dune-render.h"
#include "dune-ui.h"

typedef struct Browser Browser;
typedef struct BrowserPage BrowserPage;

typedef struct BrowserBackend {
    void *ctx;
    bool (*pump)(Browser *b); /* 处理系统事件；false = 退出 */
    void (*present)(Browser *b, DuneCanvas *window);
    void (*open_url)(Browser *b, const char *url);
    void (*shutdown)(Browser *b);
    bool headless;
} BrowserBackend;

typedef struct {
    int x, y, w, h; /* 页面在窗口中的逻辑矩形 */
    float scale;    /* 页面像素 → 窗口像素 */
    bool valid;
} BrowserPageRect;

struct Browser {
    int win_w, win_h;
    float dpr;
    DuneCanvas *window;
    DuneCanvas *chrome;
    bool chrome_dirty;
    BrowserBackend *backend;

    float mouse_x, mouse_y;
    bool mouse_down, prev_down;
    bool mouse_pressed, mouse_released;
    bool shift, ctrl, alt, cmd;
    bool page_down;
    bool chrome_press;
    float wheel;
    char key[32];
    bool quit;

    DuneBackend page_backend;
    BrowserPageRect page_rect;
    int page_w, page_h;

    char root[1024];
    char manifest[1024];
    BrowserPage *pages;
    int page_count;
    char current[1024];
    char current_title[256];
    int page_index;
    char error[2048];
    bool error_active;
    bool sidebar_open;
    bool immersive;
    int lang; /* 0 中文 · 1 English · 2 日本語 */
    int hover_id;
    int frame_no;
    double last_present_time;
    float fps;
    bool headless;

    char history[32][1024];
    int hist_len;
    int hist_pos;

    enum {
        REQ_NONE,
        REQ_PAGE,
        REQ_RELOAD,
        REQ_BACK,
        REQ_FORWARD,
        REQ_QUIT
    } req;
    char req_path[1024];
};

Browser *browser_new(int win_w, int win_h, float dpr);
void browser_free(Browser *b);
int browser_run(Browser *b, const char *root, const char *start_page);
void browser_resize(Browser *b, int win_w, int win_h, float dpr);
void browser_draw(Browser *b, DuneCanvas *page);
void browser_present(Browser *b, DuneCanvas *page);

/* 后端回调 */
bool browser_page_poll(DuneBackend *backend, DuneInput *in);
void browser_page_present(DuneBackend *backend, DuneCanvas *page);
void browser_page_size(DuneBackend *backend, int req_w, int req_h, int *out_w,
                       int *out_h);
void browser_page_title(DuneBackend *backend, const char *title);
void browser_page_navigate(DuneBackend *backend, const char *path);
void browser_page_log(DuneBackend *backend, const char *text);

/* 后端 */
BrowserBackend *browser_backend_headless(Browser *b, int frames,
                                         const char *events,
                                         const char *shot_path,
                                         int shot_frame,
                                         const char *frame_dir);
BrowserBackend *browser_backend_cocoa(Browser *b);
void browser_headless_finish(Browser *b);

#endif
