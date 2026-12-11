#include "dune-browser.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#include "dune-embed.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

struct BrowserPage {
    char file[256];
    char title[128];
    char title_en[128];
    char sub[128];
    char sub_en[128];
    char icon[32];
};
typedef struct BrowserPage PageInfo;

static const PageInfo kDefaultPages[] = {
    {"00-首页.dui", "首页", "Home", "欢迎 · 索引", "Welcome", "grid"},
    {"01-计数器.dui", "计数器", "Counter", "即时模式", "Immediate mode", "plus"},
    {"02-调色板.dui", "调色板", "Palette", "滑杆与状态", "Sliders & state", "sun"},
    {"03-数据图.dui", "数据图", "Charts", "列表与图表", "Lists & charts", "layers"},
    {"04-多语言.dui", "多语言", "Languages", "七种关键字", "Seven packs", "globe"},
    {"05-沙丘.dui", "沙丘", "Dunes", "动画与粒子", "Motion", "spark"},
    {"06-关于.dui", "关于", "About", "引擎与语言", "Engine", "info"},
    {"07-English.dui", "English", "English", "英文关键字", "English keywords", "globe"},
};

static const int kDefaultPageCount =
    (int)(sizeof(kDefaultPages) / sizeof(kDefaultPages[0]));

static const char *kStrings[][3] = {
    /* 0 */ {"页面", "Pages", "ページ"},
    /* 1 */ {"就绪", "Ready", "準備完了"},
    /* 2 */ {"软件光栅器 · TrueType 轮廓 · 无 WebView", "Software rasterizer · TrueType outlines",
             "ソフトウェアラスタライザ"},
    /* 3 */ {"自绘引擎", "Self-drawn", "自前描画"},
    /* 4 */ {"页面无法运行", "Page failed to run", "ページを実行できません"},
    /* 5 */ {"重试", "Retry", "再試行"},
    /* 6 */ {"请选择一个页面", "Choose a page", "ページを選択"},
    /* 7 */ {"第 ", "Frame ", "フレーム "},
    /* 8 */ {" 帧", "", ""},
    /* 9 */ {"缩放", "Zoom", "ズーム"},
};

enum {
    CHROME_NONE = 0,
    CHROME_BACK = 1,
    CHROME_FORWARD = 2,
    CHROME_RELOAD = 3,
    CHROME_LANG = 4,
    CHROME_SIDEBAR = 5,
    CHROME_PAGE0 = 10,
    CHROME_RETRY = 50
};

static const char *tr(const Browser *b, int key) {
    int l = b->lang;
    if (l < 0 || l > 2) l = 0;
    return kStrings[key][l];
}

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!src) src = "";
    snprintf(dst, cap, "%s", src);
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static void dir_name(const char *path, char *out, size_t cap) {
    snprintf(out, cap, "%s", path);
    char *slash = strrchr(out, '/');
    if (slash) {
        if (slash == out)
            slash[1] = '\0';
        else
            *slash = '\0';
    } else {
        snprintf(out, cap, ".");
    }
}

static bool path_exists_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int page_index_of(const Browser *b, const char *path) {
    const char *name = base_name(path);
    for (int i = 0; i < b->page_count; i++) {
        if (strcmp(b->pages[i].file, name) == 0) return i;
    }
    return -1;
}

static void page_title_of(const Browser *b, const char *path, int lang,
                          char *out, size_t cap) {
    int idx = page_index_of(b, path);
    if (idx >= 0)
        snprintf(out, cap, "%s", lang == 0 ? b->pages[idx].title
                                          : b->pages[idx].title_en);
    else
        snprintf(out, cap, "%s", base_name(path));
}

static void join_path(const Browser *b, const char *path, char *out,
                      size_t cap) {
    if (!path) path = "";
    if (path[0] == '/')
        snprintf(out, cap, "%s", path);
    else
        snprintf(out, cap, "%s/%s", b->root, path);
}

/* ------------------------------------------------------------------ */
/* 布局                                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    int sidebar_w;
    int content_x, content_y, content_w, content_h;
    int page_x, page_y, page_w, page_h;
    float fit;
} Layout;

static void compute_layout(Browser *b, Layout *l) {
    l->sidebar_w = (b->sidebar_open && !b->immersive) ? 260 : 0;
    if (b->immersive) {
        l->content_x = 0;
        l->content_y = 76;
        l->content_w = b->win_w;
        l->content_h = b->win_h - 76;
    } else {
        l->content_x = l->sidebar_w + 28;
        l->content_y = 94;
        l->content_w = b->win_w - l->content_x - 28;
        l->content_h = b->win_h - l->content_y - 54;
    }
    if (l->content_w < 200) l->content_w = 200;
    if (l->content_h < 160) l->content_h = 160;
    int avail_w = l->content_w - (b->immersive ? 0 : 16);
    int avail_h = l->content_h - (b->immersive ? 0 : 16);
    float sx = (float)avail_w / (float)(b->page_w > 0 ? b->page_w : 1280);
    float sy = (float)avail_h / (float)(b->page_h > 0 ? b->page_h : 800);
    float fit = sx < sy ? sx : sy;
    if (fit > 1.0f) fit = 1.0f;
    if (fit < 0.15f) fit = 0.15f;
    l->fit = fit;
    l->page_w = (int)lroundf((float)b->page_w * fit);
    l->page_h = (int)lroundf((float)b->page_h * fit);
    l->page_x = l->content_x + (l->content_w - l->page_w) / 2;
    l->page_y = l->content_y + (l->content_h - l->page_h) / 2;
    b->page_rect.x = l->page_x;
    b->page_rect.y = l->page_y;
    b->page_rect.w = l->page_w;
    b->page_rect.h = l->page_h;
    b->page_rect.scale = fit;
    b->page_rect.valid = true;
}

/* ------------------------------------------------------------------ */
/* 文字辅助                                                            */
/* ------------------------------------------------------------------ */

static void text_l(DuneCanvas *c, const char *s, float x, float y, float size,
                   uint32_t color, float alpha, bool bold) {
    dc_text(c, s, x, y, size, color, alpha, bold);
}

static void text_center(DuneCanvas *c, const char *s, float x, float w, float y,
                        float size, uint32_t color, float alpha, bool bold) {
    float tw = dc_text_width(s, size, bold);
    dc_text(c, s, x + (w - tw) * 0.5f, y, size, color, alpha, bold);
}

static void pill(DuneCanvas *c, float x, float y, float w, float h,
                 uint32_t fill, uint32_t border, float radius) {
    dc_round_rect(c, x, y, w, h, radius, fill, 1);
    if (border) dc_stroke_round_rect(c, x, y, w, h, radius, 1, border, 1);
}

static void nav_button(DuneCanvas *c, Browser *b, int id, float x, float y,
                       const char *icon, bool enabled) {
    bool hover = b->hover_id == id;
    if (hover && enabled)
        dc_circle(c, x + 18, y + 18, 18, 0xFFFFFF, 0.08);
    uint32_t col = enabled ? 0xD8DCE6 : 0x454A58;
    dc_icon(c, icon, x + 8, y + 8, 20, col, 1);
}

/* ------------------------------------------------------------------ */
/* 浏览器绘制                                                          */
/* ------------------------------------------------------------------ */

static int chrome_hit(Browser *b, float mx, float my);

static void draw_sidebar(Browser *b, DuneCanvas *c) {
    if (!b->sidebar_open) return;
    dc_rect(c, 0, 76, 260, b->win_h - 76, 0x101116, 1);
    dc_line(c, 259, 76, 259, b->win_h - 34, 1, 0x23252F, 1);
    text_l(c, tr(b, 0), 24, 102, 13, 0x6F7484, 1, true);
    char count[32];
    snprintf(count, sizeof(count), "%d", b->page_count);
    float cw = dc_text_width(count, 11, false);
    pill(c, 232 - cw, 99, cw + 16, 20, 0x1A1C24, 0, 10);
    text_l(c, count, 240 - cw + 4, 103, 11, 0x8A8F9E, 1, false);

    int y = 132;
    for (int i = 0; i < b->page_count; i++) {
        bool active = b->page_index == i;
        bool hover = b->hover_id == CHROME_PAGE0 + i;
        if (active) {
            pill(c, 14, (float)y, 232, 54, 0x1A1C24, 0x2E3140, 12);
            dc_round_rect(c, 14, (float)y + 14, 3, 26, 2, 0xE8C37A, 1);
        } else if (hover) {
            pill(c, 14, (float)y, 232, 54, 0x171922, 0, 12);
        }
        char num[8];
        snprintf(num, sizeof(num), "%02d", i);
        text_l(c, num, 32, (float)y + 18, 11, active ? 0xE8C37A : 0x5C6170,
               1, true);
        text_l(c, b->lang == 0 ? b->pages[i].title : b->pages[i].title_en,
               58, (float)y + 10, 15, active ? 0xF2EDE2 : 0xA8ADBA, 1, true);
        text_l(c, b->lang == 0 ? b->pages[i].sub : b->pages[i].sub_en, 58,
               (float)y + 30, 11, active ? 0x9AA0AE : 0x5C6170, 1, false);
        y += 60;
    }

    int fy = b->win_h - 128;
    dc_line(c, 24, (float)fy - 14, 236, (float)fy - 14, 1, 0x23252F, 1);
    dc_icon(c, "layers", 24, (float)fy, 16, 0xE8C37A, 1);
    text_l(c, b->lang == 0 ? "软件光栅器" : "Software rasterizer", 48,
           (float)fy - 1, 12, 0x8A8F9E, 1, true);
    text_l(c, "TrueType · 60 FPS", 48, (float)fy + 17, 11, 0x5C6170, 1, false);
}

static void draw_topbar(Browser *b, DuneCanvas *c) {
    dc_gradient(c, 0, 0, (float)b->win_w, 76, 0x15171E, 0x0F1015, true, 1);
    dc_line(c, 0, 75, (float)b->win_w, 75, 1, 0x262833, 1);
    if (!b->immersive) {
        dc_icon(c, "layers", 24, 25, 24, 0xE8C37A, 1);
        text_l(c, "DUNE", 56, 24, 18, 0xF2EDE2, 1, true);
        text_l(c,
               b->lang == 0 ? "界面浏览器"
                            : (b->lang == 1 ? "UI Browser" : "UI ブラウザ"),
               57, 48, 10, 0x6F7484, 1, false);
    }

    float bx = b->immersive ? 20 : 232;
    bool can_back = b->hist_pos > 0;
    bool can_fwd = b->hist_pos + 1 < b->hist_len;
    nav_button(c, b, CHROME_BACK, bx, 20, "back", can_back);
    nav_button(c, b, CHROME_FORWARD, bx + 40, 20, "forward", can_fwd);
    nav_button(c, b, CHROME_RELOAD, bx + 80, 20, "reload", true);

    float ax = b->immersive ? 150 : 372;
    float aw = (float)b->win_w - ax - 210;
    if (aw < 240) aw = 240;
    pill(c, ax, 19, aw, 38, 0x171922, 0x2A2D39, 12);
    dc_circle(c, ax + 19, 38, 4, 0x5FB49C, 1);
    text_l(c, "dune://", ax + 32, 29, 12, 0x5C6170, 1, false);
    char path[512];
    if (b->current_title[0]) {
        snprintf(path, sizeof(path), "%s", b->current_title);
    } else if (b->current[0]) {
        page_title_of(b, b->current, b->lang, path, sizeof(path));
    } else {
        snprintf(path, sizeof(path), "%s", tr(b, 6));
    }
    text_l(c, path, ax + 84, 27, 14, 0xE6E9F0, 1, true);
    pill(c, ax + aw - 70, 27, 54, 22, 0xE8C37A, 0, 11);
    text_center(c, tr(b, 3), ax + aw - 70, 54, 30, 10, 0x17130A, 1, true);

    float lx = (float)b->win_w - 190;
    bool lh = b->hover_id == CHROME_LANG;
    if (lh) dc_round_rect(c, lx, 20, 90, 34, 10, 0xFFFFFF, 0.08f);
    const char *lang_label = b->lang == 0 ? "中文" : (b->lang == 1 ? "EN" : "日本語");
    dc_icon(c, "globe", lx + 10, 27, 18, 0xA8ADBA, 1);
    text_l(c, lang_label, lx + 34, 28, 12, 0xA8ADBA, 1, true);

    if (!b->immersive) {
        float sx = (float)b->win_w - 88;
        if (b->hover_id == CHROME_SIDEBAR)
            dc_circle(c, sx + 18, 37, 18, 0xFFFFFF, 0.08);
        dc_icon(c, "grid", sx + 8, 27, 20, 0xA8ADBA, 1);
    }
}

static void draw_content_base(Browser *b, DuneCanvas *c) {
    Layout l;
    compute_layout(b, &l);
    dc_rect(c, (float)l.sidebar_w, 76, (float)(b->win_w - l.sidebar_w),
            (float)(b->win_h - 76), 0x0A0B0F, 1);

    if (b->error_active) {
        float cw = 560, ch = 286;
        float cx = l.content_x + (l.content_w - cw) / 2;
        float cy = l.content_y + (l.content_h - ch) / 2;
        dc_shadow(c, cx, cy, cw, ch, 24, 40, 0x000000, 0.45f);
        dc_round_rect(c, cx, cy, cw, ch, 24, 0x15171E, 1);
        dc_stroke_round_rect(c, cx, cy, cw, ch, 24, 1, 0x333747, 1);
        dc_circle(c, cx + cw / 2, cy + 62, 26, 0xE4572E, 0.14f);
        dc_icon(c, "info", cx + cw / 2 - 14, cy + 48, 28, 0xE4572E, 1);
        text_center(c, tr(b, 4), cx, cw, cy + 104, 24, 0xF2EDE2, 1, true);
        dc_paragraph(c, b->error[0] ? b->error : tr(b, 6), cx + 40, cy + 146,
                     cw - 80, 13, 21, 0x9AA0AE, 1, false);
        pill(c, cx + cw / 2 - 60, cy + ch - 62, 120, 38, 0xE8C37A, 0, 12);
        text_center(c, tr(b, 5), cx + cw / 2 - 60, 120, cy + ch - 53, 14,
                    0x17130A, 1, true);
        return;
    }
    if (b->immersive) return;

    dc_shadow(c, (float)l.page_x - 6, (float)l.page_y - 6,
              (float)l.page_w + 12, (float)l.page_h + 12, 20, 42, 0x000000,
              0.55f);
    dc_round_rect(c, (float)l.page_x - 7, (float)l.page_y - 7,
                  (float)l.page_w + 14, (float)l.page_h + 14, 20, 0x14161C, 1);
    dc_stroke_round_rect(c, (float)l.page_x - 7, (float)l.page_y - 7,
                         (float)l.page_w + 14, (float)l.page_h + 14, 20, 1,
                         0x2E3140, 1);
}

static void draw_page_content(Browser *b, DuneCanvas *page) {
    if (!page || b->error_active) return;
    Layout l;
    compute_layout(b, &l);
    dc_clip_push(b->window, (float)l.page_x, (float)l.page_y, (float)l.page_w,
                 (float)l.page_h);
    dc_blit(b->window, page, (float)l.page_x, (float)l.page_y,
            (float)l.page_w, (float)l.page_h, 1);
    dc_clip_pop(b->window);
    if (b->immersive) return;
    char zoom[32];
    snprintf(zoom, sizeof(zoom), "%d%%", (int)lroundf(l.fit * 100));
    pill(b->window, (float)l.page_x + l.page_w - 62,
         (float)l.page_y + l.page_h - 30, 50, 22, 0x0E0F13, 0x2E3140, 10);
    text_center(b->window, zoom, (float)l.page_x + l.page_w - 62, 50,
                (float)l.page_y + l.page_h - 25, 10, 0x8A8F9E, 1, true);
}

static void draw_status(Browser *b) {
    DuneCanvas *c = b->window;
    dc_rect(c, 0, (float)b->win_h - 34, (float)b->win_w, 34, 0x0E0F13, 1);
    dc_line(c, 0, (float)b->win_h - 34, (float)b->win_w,
            (float)b->win_h - 34, 1, 0x23252F, 1);
    const char *state = b->error_active ? "ERROR" : tr(b, 1);
    uint32_t dot = b->error_active ? 0xE4572E : 0x5FB49C;
    dc_circle(c, 22, (float)b->win_h - 17, 3, dot, 1);
    text_l(c, state, 32, (float)b->win_h - 24, 11, 0x8A8F9E, 1, true);
    text_l(c, tr(b, 2), 120, (float)b->win_h - 24, 11, 0x5C6170, 1, false);
    char right[128];
    snprintf(right, sizeof(right), "%s%d%s · %d FPS · %d×%d", tr(b, 7),
             b->frame_no, tr(b, 8), (int)lroundf(b->fps), b->win_w, b->win_h);
    float rw = dc_text_width(right, 11, false);
    text_l(c, right, (float)b->win_w - 24 - rw, (float)b->win_h - 24, 11,
           0x5C6170, 1, false);
}

void browser_draw(Browser *b, DuneCanvas *page) {
    if (!b || !b->window) return;
    int hit = chrome_hit(b, b->mouse_x, b->mouse_y);
    if (hit != b->hover_id) {
        b->hover_id = hit;
        b->chrome_dirty = true;
    }
    if (!b->chrome || b->chrome_dirty) {
        if (!b->chrome) return;
        dc_clear(b->chrome, 0x0B0C10);
        draw_topbar(b, b->chrome);
        draw_sidebar(b, b->chrome);
        draw_content_base(b, b->chrome);
        b->chrome_dirty = false;
    }
    dc_blit(b->window, b->chrome, 0, 0, (float)b->win_w, (float)b->win_h, 1);
    draw_page_content(b, page);
    if (!b->immersive) draw_status(b);
}

void browser_present(Browser *b, DuneCanvas *page) {
    if (!b) return;
    if (getenv("DUNE_BROWSER_DEBUG"))
        fprintf(stderr, "[browser] present frame=%d page=%p\n", b->frame_no,
                (void *)page);
    if (page) {
        int pw = dc_logical_width(page);
        int ph = dc_logical_height(page);
        if (pw != b->page_w || ph != b->page_h) {
            b->page_w = pw;
            b->page_h = ph;
            b->chrome_dirty = true;
        }
    }
    b->frame_no++;
    double t = now_seconds();
    if (b->last_present_time > 0) {
        double dt = t - b->last_present_time;
        if (dt > 0.0001) {
            float fps = (float)(1.0 / dt);
            if (fps > 240) fps = 240;
            if (fps < 1) fps = 1;
            b->fps = b->fps * 0.9f + fps * 0.1f;
        }
    }
    b->last_present_time = t;
    browser_draw(b, page);
    if (b->backend && b->backend->present)
        b->backend->present(b, b->window);
}

/* ------------------------------------------------------------------ */
/* 输入与浏览器动作                                                     */
/* ------------------------------------------------------------------ */

static int chrome_hit(Browser *b, float mx, float my) {
    Layout l;
    compute_layout(b, &l);
    if (my >= 0 && my < 76) {
        if (mx >= 232 && mx < 268) return CHROME_BACK;
        if (mx >= 272 && mx < 308) return CHROME_FORWARD;
        if (mx >= 312 && mx < 348) return CHROME_RELOAD;
        if (mx >= b->win_w - 190 && mx < b->win_w - 100) return CHROME_LANG;
        if (!b->immersive && mx >= b->win_w - 88 && mx < b->win_w - 52)
            return CHROME_SIDEBAR;
    }
    if (b->sidebar_open && mx >= 14 && mx < 246 && my >= 132) {
        int idx = (int)((my - 132) / 60);
        if (idx >= 0 && idx < b->page_count &&
            my < 132 + b->page_count * 60)
            return CHROME_PAGE0 + idx;
    }
    if (b->error_active) {
        float cw = 560, ch = 286;
        float cx = l.content_x + (l.content_w - cw) / 2;
        float cy = l.content_y + (l.content_h - ch) / 2;
        if (mx >= cx + cw / 2 - 60 && mx < cx + cw / 2 + 60 &&
            my >= cy + ch - 62 && my < cy + ch - 24)
            return CHROME_RETRY;
    }
    return 0;
}

static void request(Browser *b, int req, const char *path) {
    if (getenv("DUNE_BROWSER_DEBUG"))
        fprintf(stderr, "[browser] request %d path=%s\n", req,
                path ? path : "(null)");
    b->req = req;
    if (path) copy_str(b->req_path, sizeof(b->req_path), path);
    if (b->page_backend.poll) dui_close_window();
}

static void activate(Browser *b, int id) {
    if (id >= CHROME_PAGE0 && id < CHROME_PAGE0 + b->page_count) {
        request(b, REQ_PAGE, b->pages[id - CHROME_PAGE0].file);
        return;
    }
    switch (id) {
        case CHROME_BACK:
            if (b->hist_pos > 0) request(b, REQ_BACK, NULL);
            break;
        case CHROME_FORWARD:
            if (b->hist_pos + 1 < b->hist_len) request(b, REQ_FORWARD, NULL);
            break;
        case CHROME_RELOAD:
            request(b, REQ_RELOAD, NULL);
            break;
        case CHROME_LANG:
            b->lang = (b->lang + 1) % 3;
            b->chrome_dirty = true;
            break;
        case CHROME_SIDEBAR:
            b->sidebar_open = !b->sidebar_open;
            b->chrome_dirty = true;
            break;
        case CHROME_RETRY:
            request(b, REQ_RELOAD, NULL);
            break;
        default: break;
    }
}

static bool point_in_page(Browser *b, float x, float y) {
    return b->page_rect.valid && x >= b->page_rect.x &&
           x < b->page_rect.x + b->page_rect.w && y >= b->page_rect.y &&
           y < b->page_rect.y + b->page_rect.h;
}

static bool handle_chrome(Browser *b) {
    if (b->cmd) {
        if (strcmp(b->key, "left") == 0) {
            activate(b, CHROME_BACK);
            b->key[0] = '\0';
            return true;
        }
        if (strcmp(b->key, "right") == 0) {
            activate(b, CHROME_FORWARD);
            b->key[0] = '\0';
            return true;
        }
        if (strcmp(b->key, "r") == 0) {
            activate(b, CHROME_RELOAD);
            b->key[0] = '\0';
            return true;
        }
        if (strcmp(b->key, "b") == 0) {
            activate(b, CHROME_SIDEBAR);
            b->key[0] = '\0';
            return true;
        }
    }
    int hit = chrome_hit(b, b->mouse_x, b->mouse_y);
    bool consumed = false;
    if (b->mouse_pressed && hit && !b->page_down) {
        b->chrome_press = true;
        b->mouse_pressed = false;
        consumed = true;
    }
    if (b->mouse_released) {
        if (b->chrome_press) {
            b->chrome_press = false;
            if (hit) activate(b, hit);
            b->mouse_released = false;
            b->mouse_pressed = false;
            consumed = true;
        } else if (hit && !b->page_down) {
            activate(b, hit);
            b->mouse_released = false;
            b->mouse_pressed = false;
            consumed = true;
        }
    }
    return consumed;
}

bool browser_page_poll(DuneBackend *backend, DuneInput *in) {
    Browser *b = (Browser *)backend->ctx;
    if (!b || !b->backend) return false;
    if (!b->backend->pump(b)) {
        b->quit = true;
        return false;
    }
    if (b->quit) return false;
    Layout l;
    compute_layout(b, &l);

    bool in_page_now = point_in_page(b, b->mouse_x, b->mouse_y);
    bool chrome_consumed = handle_chrome(b);

    if (b->mouse_pressed && in_page_now && !chrome_consumed) {
        b->page_down = true;
    }
    bool page_released = b->mouse_released && b->page_down;
    if (page_released) b->page_down = false;

    memset(in, 0, sizeof(*in));
    if (in_page_now && b->page_rect.scale > 0) {
        in->mouse_x = (b->mouse_x - (float)b->page_rect.x) / b->page_rect.scale;
        in->mouse_y = (b->mouse_y - (float)b->page_rect.y) / b->page_rect.scale;
    } else {
        in->mouse_x = -10000;
        in->mouse_y = -10000;
    }
    in->mouse_down = b->page_down;
    in->mouse_pressed = b->mouse_pressed && in_page_now && !chrome_consumed;
    in->mouse_released = page_released;
    in->wheel = in_page_now ? b->wheel : 0;
    copy_str(in->key, sizeof(in->key), b->key);
    in->shift = b->shift;
    in->ctrl = b->ctrl;
    in->alt = b->alt;
    in->cmd = b->cmd;

    b->mouse_pressed = false;
    b->mouse_released = false;
    b->wheel = 0;
    b->key[0] = '\0';
    return !b->quit;
}

void browser_page_present(DuneBackend *backend, DuneCanvas *page) {
    Browser *b = (Browser *)backend->ctx;
    browser_present(b, page);
}

void browser_page_size(DuneBackend *backend, int req_w, int req_h, int *out_w,
                       int *out_h) {
    Browser *b = (Browser *)backend->ctx;
    if (req_w < 320) req_w = 320;
    if (req_h < 240) req_h = 240;
    if (req_w > 1600) req_w = 1600;
    if (req_h > 1200) req_h = 1200;
    int cw, ch;
    if (b->immersive) {
        cw = b->win_w;
        ch = b->win_h - 76;
    } else {
        int side = b->sidebar_open ? 260 : 0;
        cw = b->win_w - side - 56;
        ch = b->win_h - 94 - 54;
    }
    int avail_w = cw - (b->immersive ? 0 : 16);
    int avail_h = ch - (b->immersive ? 0 : 16);
    float fx = (float)avail_w / (float)req_w;
    float fy = (float)avail_h / (float)req_h;
    float fit = fx < fy ? fx : fy;
    if (fit > 1.0f) fit = 1.0f;
    if (fit < 0.15f) fit = 0.15f;
    /* 让页面画布的物理像素恰好等于屏幕上的显示尺寸，避免二次缩放。 */
    b->page_backend.scale = b->dpr * fit;
    if (getenv("DUNE_BROWSER_DEBUG"))
        fprintf(stderr, "[browser] size_for %dx%d fit=%.3f scale=%.3f\n",
                req_w, req_h, fit, b->page_backend.scale);
    b->page_w = req_w;
    b->page_h = req_h;
    b->chrome_dirty = true;
    *out_w = req_w;
    *out_h = req_h;
}

void browser_page_title(DuneBackend *backend, const char *title) {
    Browser *b = (Browser *)backend->ctx;
    if (title) {
        copy_str(b->current_title, sizeof(b->current_title), title);
        b->chrome_dirty = true;
    }
}

void browser_page_open_url(DuneBackend *backend, const char *url) {
    Browser *b = (Browser *)backend->ctx;
    if (b && b->backend && b->backend->open_url)
        b->backend->open_url(b, url);
    else if (url)
        fprintf(stderr, "外部链接：%s\n", url);
}

void browser_page_navigate(DuneBackend *backend, const char *path) {
    Browser *b = (Browser *)backend->ctx;
    if (!path) return;
    request(b, REQ_PAGE, path);
}

void browser_page_log(DuneBackend *backend, const char *text) {
    (void)backend;
    if (text) fprintf(stderr, "页面 › %s\n", text);
}

/* ------------------------------------------------------------------ */
/* 页面装载与主循环                                                     */
/* ------------------------------------------------------------------ */

static void push_history(Browser *b, const char *path) {
    if (b->hist_pos + 1 < b->hist_len) b->hist_len = b->hist_pos + 1;
    if (b->hist_len < 32) {
        copy_str(b->history[b->hist_len], sizeof(b->history[0]), path);
        b->hist_len++;
        b->hist_pos = b->hist_len - 1;
    }
}

static void browser_load(Browser *b, const char *path, bool push) {
    if (getenv("DUNE_BROWSER_DEBUG"))
        fprintf(stderr, "[browser] load %s push=%d hist=%d/%d\n", path,
                push ? 1 : 0, b->hist_pos, b->hist_len);
    char abs[1024];
    join_path(b, path, abs, sizeof(abs));
    copy_str(b->current, sizeof(b->current), path);
    b->page_index = page_index_of(b, path);
    page_title_of(b, path, b->lang, b->current_title,
                  sizeof(b->current_title));
    if (push) push_history(b, path);

    b->error_active = false;
    b->error[0] = '\0';
    b->req = REQ_NONE;
    b->req_path[0] = '\0';
    b->page_w = 1280;
    b->page_h = 800;
    b->page_rect.valid = false;
    b->chrome_dirty = true;
    b->page_down = false;
    b->chrome_press = false;

    char dir[1024];
    dir_name(abs, dir, sizeof(dir));
    dui_init(&b->page_backend);
    dui_set_base_dir(dir);
    char *err = NULL;
    int code = dune_embed_file(abs, dir, &err);
    dui_shutdown();
    if (code != 0) {
        b->error_active = true;
        copy_str(b->error, sizeof(b->error),
                 err ? err : "无法运行这个页面。");
        if (err) free(err);
    }
}

static void browser_error_loop(Browser *b) {
    while (!b->quit && b->error_active && b->req == REQ_NONE) {
        if (!b->backend->pump(b)) {
            b->quit = true;
            break;
        }
        handle_chrome(b);
        b->mouse_pressed = false;
        b->mouse_released = false;
        b->key[0] = '\0';
        browser_present(b, NULL);
    }
}

static const char *find_root(const char *hint, char *out, size_t cap) {
    const char *cands[16];
    int n = 0;
    if (hint && *hint) cands[n++] = hint;
    const char *env = getenv("DUNE_UI_ROOT");
    if (env && *env) cands[n++] = env;
    cands[n++] = "示例";
    cands[n++] = "../示例";
    cands[n++] = "../../示例";
    cands[n++] = "Dune界面语言/示例";
    cands[n++] = "../Dune界面语言/示例";
    char exe_cands[6][PATH_MAX];
    int nex = 0;
#ifdef __APPLE__
    char exe[PATH_MAX];
    uint32_t size = sizeof(exe);
    if (_NSGetExecutablePath(exe, &size) == 0) {
        char resolved[PATH_MAX];
        if (realpath(exe, resolved)) {
            char dir[PATH_MAX];
            snprintf(dir, sizeof(dir), "%s", resolved);
            char *slash = strrchr(dir, '/');
            if (slash) *slash = '\0';
            const char *rels[] = {"../Resources/示例",
                                  "../示例",
                                  "../../示例",
                                  "../../../示例",
                                  "../../../../示例"};
            for (size_t k = 0; k < sizeof(rels) / sizeof(rels[0]) && nex < 6;
                 k++) {
                snprintf(exe_cands[nex], sizeof(exe_cands[0]), "%s/%s", dir,
                         rels[k]);
                cands[n++] = exe_cands[nex++];
            }
        }
    }
#endif
    for (int i = 0; i < n; i++) {
        if (path_exists_dir(cands[i])) {
            snprintf(out, cap, "%s", cands[i]);
            return out;
        }
    }
    return NULL;
}

static void set_pages(Browser *b, const PageInfo *pages, int count) {
    free(b->pages);
    b->pages = NULL;
    b->page_count = 0;
    if (count <= 0) return;
    b->pages = (BrowserPage *)calloc((size_t)count, sizeof(BrowserPage));
    if (!b->pages) return;
    for (int i = 0; i < count; i++) {
        copy_str(b->pages[i].file, sizeof(b->pages[i].file), pages[i].file);
        copy_str(b->pages[i].title, sizeof(b->pages[i].title),
                 pages[i].title);
        copy_str(b->pages[i].title_en, sizeof(b->pages[i].title_en),
                 pages[i].title_en);
        copy_str(b->pages[i].sub, sizeof(b->pages[i].sub), pages[i].sub);
        copy_str(b->pages[i].sub_en, sizeof(b->pages[i].sub_en),
                 pages[i].sub_en);
        copy_str(b->pages[i].icon, sizeof(b->pages[i].icon), pages[i].icon);
    }
    b->page_count = count;
}

static char *trim_line(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
                     s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = '\0';
    return s;
}

/* 页面清单：每行 文件|中文名|英文名|中文副标题|英文副标题|图标 */
static bool load_manifest(Browser *b) {
    if (!b->manifest[0]) return false;
    char path[PATH_MAX];
    if (b->manifest[0] == '/')
        snprintf(path, sizeof(path), "%s", b->manifest);
    else {
        snprintf(path, sizeof(path), "%s", b->manifest);
        FILE *probe = fopen(path, "rb");
        if (!probe) {
            snprintf(path, sizeof(path), "%s/%s", b->root, b->manifest);
        } else {
            fclose(probe);
        }
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "dune-browse：无法读取页面清单 %s\n", path);
        return false;
    }
    PageInfo *list = NULL;
    int count = 0, cap = 0;
    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        char *s = trim_line(line);
        if (!*s || *s == '#') continue;
        char *fields[6] = {0};
        int nf = 0;
        char *p = s;
        fields[nf++] = p;
        while (nf < 6) {
            char *bar = strchr(p, '|');
            if (!bar) break;
            *bar = '\0';
            p = bar + 1;
            fields[nf++] = p;
        }
        for (int k = 0; k < nf; k++) {
            char *v = fields[k];
            while (*v == ' ' || *v == '\t') v++;
            size_t vn = strlen(v);
            while (vn > 0 && (v[vn - 1] == ' ' || v[vn - 1] == '\t'))
                v[--vn] = '\0';
            fields[k] = v;
        }
        if (nf < 1 || !fields[0][0]) continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 16;
            list = (PageInfo *)realloc(list, (size_t)cap * sizeof(PageInfo));
            if (!list) exit(1);
        }
        PageInfo *it = &list[count++];
        memset(it, 0, sizeof(*it));
        copy_str(it->file, sizeof(it->file), fields[0]);
        copy_str(it->title, sizeof(it->title),
                 nf > 1 ? fields[1] : fields[0]);
        copy_str(it->title_en, sizeof(it->title_en),
                 nf > 2 ? fields[2] : it->title);
        copy_str(it->sub, sizeof(it->sub), nf > 3 ? fields[3] : "");
        copy_str(it->sub_en, sizeof(it->sub_en),
                 nf > 4 ? fields[4] : it->sub);
        copy_str(it->icon, sizeof(it->icon), nf > 5 ? fields[5] : "grid");
    }
    fclose(f);
    if (count > 0) {
        set_pages(b, list, count);
        free(list);
        return true;
    }
    free(list);
    return false;
}

Browser *browser_new(int win_w, int win_h, float dpr) {
    Browser *b = (Browser *)calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->win_w = win_w;
    b->win_h = win_h;
    b->dpr = dpr > 0 ? dpr : 1.0f;
    b->window = dc_new((int)lroundf((float)win_w * b->dpr),
                       (int)lroundf((float)win_h * b->dpr), b->dpr);
    b->chrome = dc_new((int)lroundf((float)win_w * b->dpr),
                       (int)lroundf((float)win_h * b->dpr), b->dpr);
    if (!b->window || !b->chrome) {
        if (b->window) dc_free(b->window);
        if (b->chrome) dc_free(b->chrome);
        free(b);
        return NULL;
    }
    set_pages(b, kDefaultPages, kDefaultPageCount);
    b->chrome_dirty = true;
    b->sidebar_open = true;
    b->lang = 0;
    b->fps = 60;
    b->page_w = 1280;
    b->page_h = 800;
    b->page_rect.valid = false;
    b->chrome_dirty = true;
    b->page_backend.ctx = b;
    b->page_backend.scale = b->dpr;
    b->page_backend.poll = browser_page_poll;
    b->page_backend.present = browser_page_present;
    b->page_backend.size_for = browser_page_size;
    b->page_backend.title = browser_page_title;
    b->page_backend.navigate = browser_page_navigate;
    b->page_backend.open_url = browser_page_open_url;
    b->page_backend.log = browser_page_log;
    return b;
}

void browser_resize(Browser *b, int win_w, int win_h, float dpr) {
    if (!b) return;
    if (win_w < 640) win_w = 640;
    if (win_h < 420) win_h = 420;
    b->win_w = win_w;
    b->win_h = win_h;
    if (dpr > 0) b->dpr = dpr;
    b->page_backend.scale = b->dpr;
    if (b->window) dc_free(b->window);
    if (b->chrome) dc_free(b->chrome);
    b->window = dc_new((int)lroundf((float)win_w * b->dpr),
                       (int)lroundf((float)win_h * b->dpr), b->dpr);
    b->chrome = dc_new((int)lroundf((float)win_w * b->dpr),
                       (int)lroundf((float)win_h * b->dpr), b->dpr);
    b->chrome_dirty = true;
}

void browser_free(Browser *b) {
    if (!b) return;
    if (b->backend && b->backend->shutdown) b->backend->shutdown(b);
    if (b->window) dc_free(b->window);
    if (b->chrome) dc_free(b->chrome);
    free(b->pages);
    free(b);
}

int browser_run(Browser *b, const char *root_hint, const char *start_page) {
    if (!b) return 2;
    if (!find_root(root_hint, b->root, sizeof(b->root))) {
        fprintf(stderr,
                "dune-browse：找不到页面目录。请用 --root 指定示例 目录的"
                "位置。\n");
        return 2;
    }
    if (b->manifest[0]) load_manifest(b);
    const char *start = start_page && *start_page
                            ? start_page
                            : (b->page_count > 0 ? b->pages[0].file
                                                 : "00-首页.dui");
    if (getenv("DUNE_BROWSER_DEBUG"))
        fprintf(stderr, "[browser] start page=%s root=%s\n", start, b->root);
    browser_load(b, start, true);
    if (getenv("DUNE_BROWSER_DEBUG"))
        fprintf(stderr, "[browser] after load error=%d quit=%d req=%d\n",
                b->error_active ? 1 : 0, b->quit ? 1 : 0, (int)b->req);

    while (!b->quit) {
        if (b->error_active) browser_error_loop(b);
        if (b->quit) break;
        if (b->req == REQ_NONE) break;
        int req = b->req;
        if (getenv("DUNE_BROWSER_DEBUG"))
            fprintf(stderr, "[browser] apply req %d\n", req);
        char path[1024];
        copy_str(path, sizeof(path), b->req_path);
        b->req = REQ_NONE;
        if (req == REQ_PAGE) {
            browser_load(b, path, true);
        } else if (req == REQ_RELOAD) {
            browser_load(b, b->current, false);
        } else if (req == REQ_BACK) {
            if (b->hist_pos > 0) {
                b->hist_pos--;
                browser_load(b, b->history[b->hist_pos], false);
            }
        } else if (req == REQ_FORWARD) {
            if (b->hist_pos + 1 < b->hist_len) {
                b->hist_pos++;
                browser_load(b, b->history[b->hist_pos], false);
            }
        } else if (req == REQ_QUIT) {
            break;
        }
    }
    return 0;
}
