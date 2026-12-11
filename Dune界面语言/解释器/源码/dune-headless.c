#include "dune-headless.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    HE_MOVE,
    HE_DOWN,
    HE_UP,
    HE_CLICK,
    HE_WHEEL,
    HE_KEY,
    HE_QUIT,
    HE_RESIZE,
    HE_NAV
} HeadlessEventKind;

typedef struct {
    int frame;
    HeadlessEventKind kind;
    float x;
    float y;
    char arg[512];
} HeadlessEvent;

struct DuneHeadless {
    DuneBackend backend;
    int width;
    int height;
    float scale;
    int limit;
    int frame_index;
    int frames_done;
    HeadlessEvent *events;
    int nevents;
    char *shot_path;
    int shot_frame;
    bool shot_written;
    char *frame_dir;
    float mouse_x;
    float mouse_y;
    bool down;
    bool quit;
    char key[32];
    float wheel;
    bool shift;
    bool ctrl;
    bool alt;
    bool cmd;
    char last_error[1024];
};

static void parse_events(DuneHeadless *h, const char *text) {
    if (!text || !*text) return;
    char *copy = strdup(text);
    if (!copy) return;
    int cap = 0;
    char *save = NULL;
    for (char *line = strtok_r(copy, ";\n", &save); line;
         line = strtok_r(NULL, ";\n", &save)) {
        while (*line == ' ' || *line == '\t') line++;
        if (!*line) continue;
        int frame = 1;
        char *colon = strchr(line, ':');
        char *eq = strchr(line, '=');
        if (colon && (!eq || colon < eq)) {
            char *end = NULL;
            long f = strtol(line, &end, 10);
            if (end == colon && f > 0) {
                frame = (int)f;
                line = colon + 1;
            }
        }
        char action[64] = "";
        const char *arg = "";
        eq = strchr(line, '=');
        if (eq) {
            size_t n = (size_t)(eq - line);
            if (n >= sizeof(action)) n = sizeof(action) - 1;
            memcpy(action, line, n);
            action[n] = '\0';
            arg = eq + 1;
        } else {
            snprintf(action, sizeof(action), "%s", line);
        }
        HeadlessEventKind kind;
        if (strcmp(action, "move") == 0)
            kind = HE_MOVE;
        else if (strcmp(action, "down") == 0)
            kind = HE_DOWN;
        else if (strcmp(action, "up") == 0)
            kind = HE_UP;
        else if (strcmp(action, "click") == 0)
            kind = HE_CLICK;
        else if (strcmp(action, "wheel") == 0)
            kind = HE_WHEEL;
        else if (strcmp(action, "key") == 0)
            kind = HE_KEY;
        else if (strcmp(action, "quit") == 0)
            kind = HE_QUIT;
        else if (strcmp(action, "resize") == 0)
            kind = HE_RESIZE;
        else if (strcmp(action, "nav") == 0)
            kind = HE_NAV;
        else
            continue;
        if (h->nevents == cap) {
            cap = cap ? cap * 2 : 16;
            h->events = (HeadlessEvent *)realloc(
                h->events, (size_t)cap * sizeof(HeadlessEvent));
            if (!h->events) exit(1);
        }
        HeadlessEvent *e = &h->events[h->nevents++];
        memset(e, 0, sizeof(*e));
        e->frame = frame;
        e->kind = kind;
        snprintf(e->arg, sizeof(e->arg), "%s", arg);
        if (kind == HE_MOVE || kind == HE_CLICK || kind == HE_DOWN ||
            kind == HE_UP) {
            float x = 0, y = 0;
            if (sscanf(arg, "%f,%f", &x, &y) == 2) {
                e->x = x;
                e->y = y;
            }
        }
        if (kind == HE_WHEEL) e->y = (float)atof(arg);
        if (kind == HE_RESIZE) {
            int w = 0, hh = 0;
            if (sscanf(arg, "%dx%d", &w, &hh) == 2) {
                e->x = (float)w;
                e->y = (float)hh;
            } else if (sscanf(arg, "%d,%d", &w, &hh) == 2) {
                e->x = (float)w;
                e->y = (float)hh;
            }
        }
    }
    free(copy);
}

DuneHeadless *dui_headless_new(int width, int height, float scale, int frames,
                               const char *events, const char *shot_path,
                               int shot_frame, const char *frame_dir) {
    DuneHeadless *h = (DuneHeadless *)calloc(1, sizeof(*h));
    if (!h) return NULL;
    h->backend.scale = scale > 0 ? scale : 1.0f;
    h->backend.headless = true;
    h->width = width;
    h->height = height;
    h->limit = frames;
    h->frame_index = 1;
    h->shot_frame = shot_frame;
    if (shot_path && *shot_path) h->shot_path = strdup(shot_path);
    if (frame_dir && *frame_dir) h->frame_dir = strdup(frame_dir);
    parse_events(h, events);
    snprintf(h->last_error, sizeof(h->last_error), "%s", "");
    return h;
}

static bool headless_poll(DuneBackend *backend, DuneInput *in) {
    DuneHeadless *h = (DuneHeadless *)backend->ctx;
    if (h->quit) return false;
    if (h->limit > 0 && h->frame_index > h->limit) return false;
    memset(in, 0, sizeof(*in));
    in->wheel = 0;
    for (int i = 0; i < h->nevents; i++) {
        HeadlessEvent *e = &h->events[i];
        if (e->frame != h->frame_index) continue;
        switch (e->kind) {
            case HE_MOVE:
                h->mouse_x = e->x;
                h->mouse_y = e->y;
                break;
            case HE_DOWN:
                h->mouse_x = e->x;
                h->mouse_y = e->y;
                h->down = true;
                break;
            case HE_UP:
                h->mouse_x = e->x;
                h->mouse_y = e->y;
                h->down = false;
                break;
            case HE_CLICK:
                h->mouse_x = e->x;
                h->mouse_y = e->y;
                h->down = false;
                in->mouse_released = true;
                break;
            case HE_WHEEL:
                h->wheel += e->y;
                break;
            case HE_KEY:
                snprintf(h->key, sizeof(h->key), "%s", e->arg);
                if (strncmp(e->arg, "shift+", 6) == 0) h->shift = true;
                if (strncmp(e->arg, "ctrl+", 5) == 0) h->ctrl = true;
                break;
            case HE_QUIT:
                h->quit = true;
                break;
            case HE_RESIZE:
                dui_resize((int)e->x, (int)e->y);
                break;
            case HE_NAV:
                dui_navigate(e->arg);
                break;
        }
    }
    if (h->quit) return false;
    in->mouse_x = h->mouse_x;
    in->mouse_y = h->mouse_y;
    in->mouse_down = h->down;
    in->wheel += h->wheel;
    h->wheel = 0;
    snprintf(in->key, sizeof(in->key), "%s", h->key);
    h->key[0] = '\0';
    in->shift = h->shift;
    in->ctrl = h->ctrl;
    in->alt = h->alt;
    in->cmd = h->cmd;
    return true;
}

static void headless_present(DuneBackend *backend, DuneCanvas *canvas) {
    DuneHeadless *h = (DuneHeadless *)backend->ctx;
    if (h->frame_dir && canvas) {
        char path[2048];
        snprintf(path, sizeof(path), "%s/frame-%04d.png", h->frame_dir,
                 h->frame_index);
        if (!dc_write_png(canvas, path)) {
            snprintf(h->last_error, sizeof(h->last_error),
                     "无法写出第 %d 帧到 %s", h->frame_index, path);
        }
    }
    bool want = false;
    if (h->shot_path) {
        if (h->shot_frame > 0 && h->frame_index == h->shot_frame)
            want = true;
        else if (h->shot_frame <= 0 && h->limit > 0 &&
                 h->frame_index == h->limit)
            want = true;
        else if (h->shot_frame <= 0 && h->limit <= 0 && !h->shot_written)
            want = true;
    }
    if (want && canvas && h->shot_path) {
        if (dc_write_png(canvas, h->shot_path))
            h->shot_written = true;
        else
            snprintf(h->last_error, sizeof(h->last_error),
                     "无法写出截图到 %s", h->shot_path);
    }
    h->frames_done = h->frame_index;
    h->frame_index++;
}

static void headless_size(DuneBackend *backend, int req_w, int req_h, int *out_w,
                          int *out_h) {
    DuneHeadless *h = (DuneHeadless *)backend->ctx;
    (void)req_w;
    (void)req_h;
    *out_w = h->width;
    *out_h = h->height;
}

static void headless_noop_title(DuneBackend *backend, const char *title) {
    (void)backend;
    (void)title;
}

static void headless_open_url(DuneBackend *backend, const char *url) {
    (void)backend;
    if (url) fprintf(stderr, "外部链接：%s\n", url);
}

static void headless_shutdown(DuneBackend *backend) { (void)backend; }

DuneBackend *dui_headless_backend(DuneHeadless *h) {
    if (!h) return NULL;
    h->backend.ctx = h;
    h->backend.poll = headless_poll;
    h->backend.present = headless_present;
    h->backend.size_for = headless_size;
    h->backend.title = headless_noop_title;
    h->backend.open_url = headless_open_url;
    return &h->backend;
}

int dui_headless_frames(const DuneHeadless *h) {
    return h ? h->frames_done : 0;
}

bool dui_headless_shot_written(const DuneHeadless *h) {
    return h ? h->shot_written : false;
}

const char *dui_headless_last_error(const DuneHeadless *h) {
    return h ? h->last_error : "";
}

void dui_headless_finish(DuneHeadless *h) {
    if (!h) return;
    DuneCanvas *c = dui_canvas();
    if (h->shot_path && !h->shot_written && c) {
        if (dc_write_png(c, h->shot_path)) h->shot_written = true;
    }
}

void dui_headless_free(DuneHeadless *h) {
    if (!h) return;
    free(h->events);
    free(h->shot_path);
    free(h->frame_dir);
    free(h);
}
