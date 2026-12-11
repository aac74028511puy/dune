#include "dune-browser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef enum {
    BE_MOVE,
    BE_DOWN,
    BE_UP,
    BE_CLICK,
    BE_WHEEL,
    BE_KEY,
    BE_QUIT,
    BE_RESIZE
} BeKind;

typedef struct {
    int frame;
    BeKind kind;
    float x, y;
    char arg[512];
} BeEvent;

typedef struct {
    BrowserBackend backend;
    Browser *b;
    int limit;
    int frame_index;
    BeEvent *events;
    int nevents;
    char *shot;
    int shot_frame;
    bool shot_written;
    char *frame_dir;
    bool finished;
} BeHeadless;

static void parse_events(BeHeadless *h, const char *text) {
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
        BeKind kind;
        if (strcmp(action, "move") == 0)
            kind = BE_MOVE;
        else if (strcmp(action, "down") == 0)
            kind = BE_DOWN;
        else if (strcmp(action, "up") == 0)
            kind = BE_UP;
        else if (strcmp(action, "click") == 0)
            kind = BE_CLICK;
        else if (strcmp(action, "wheel") == 0)
            kind = BE_WHEEL;
        else if (strcmp(action, "key") == 0)
            kind = BE_KEY;
        else if (strcmp(action, "quit") == 0)
            kind = BE_QUIT;
        else if (strcmp(action, "resize") == 0)
            kind = BE_RESIZE;
        else
            continue;
        if (h->nevents == cap) {
            cap = cap ? cap * 2 : 16;
            h->events = (BeEvent *)realloc(h->events,
                                           (size_t)cap * sizeof(BeEvent));
            if (!h->events) exit(1);
        }
        BeEvent *e = &h->events[h->nevents++];
        memset(e, 0, sizeof(*e));
        e->frame = frame;
        e->kind = kind;
        snprintf(e->arg, sizeof(e->arg), "%s", arg);
        if (kind == BE_MOVE || kind == BE_DOWN || kind == BE_UP ||
            kind == BE_CLICK) {
            float x = 0, y = 0;
            if (sscanf(arg, "%f,%f", &x, &y) == 2) {
                e->x = x;
                e->y = y;
            }
        }
        if (kind == BE_WHEEL) e->y = (float)atof(arg);
        if (kind == BE_RESIZE) {
            int w = 0, hh = 0;
            if (sscanf(arg, "%dx%d", &w, &hh) == 2) {
                e->x = (float)w;
                e->y = (float)hh;
            }
        }
    }
    free(copy);
}

static void apply_key(Browser *b, const char *arg) {
    b->shift = false;
    b->ctrl = false;
    b->alt = false;
    b->cmd = false;
    const char *p = arg;
    for (;;) {
        if (strncmp(p, "cmd+", 4) == 0) {
            b->cmd = true;
            p += 4;
        } else if (strncmp(p, "ctrl+", 5) == 0) {
            b->ctrl = true;
            p += 5;
        } else if (strncmp(p, "alt+", 4) == 0) {
            b->alt = true;
            p += 4;
        } else if (strncmp(p, "shift+", 6) == 0) {
            b->shift = true;
            p += 6;
        } else {
            break;
        }
    }
    snprintf(b->key, sizeof(b->key), "%s", p);
}

static bool be_pump(Browser *b) {
    BeHeadless *h = (BeHeadless *)b->backend->ctx;
    if (b->quit) return false;
    if (h->limit > 0 && h->frame_index > h->limit) return false;
    for (int i = 0; i < h->nevents; i++) {
        BeEvent *e = &h->events[i];
        if (e->frame != h->frame_index) continue;
        switch (e->kind) {
            case BE_MOVE:
                b->mouse_x = e->x;
                b->mouse_y = e->y;
                break;
            case BE_DOWN:
                b->mouse_x = e->x;
                b->mouse_y = e->y;
                b->mouse_down = true;
                b->mouse_pressed = true;
                break;
            case BE_UP:
                b->mouse_x = e->x;
                b->mouse_y = e->y;
                b->mouse_down = false;
                b->mouse_released = true;
                break;
            case BE_CLICK:
                b->mouse_x = e->x;
                b->mouse_y = e->y;
                b->mouse_down = false;
                b->mouse_pressed = true;
                b->mouse_released = true;
                break;
            case BE_WHEEL:
                b->wheel += e->y;
                break;
            case BE_KEY:
                apply_key(b, e->arg);
                break;
            case BE_QUIT:
                b->quit = true;
                return false;
            case BE_RESIZE: {
                int w = (int)e->x, hh = (int)e->y;
                if (w >= 640 && hh >= 420) browser_resize(b, w, hh, b->dpr);
                break;
            }
        }
    }
    if (b->quit) return false;
    return true;
}

static void save_frame(BeHeadless *h, Browser *b) {
    if (h->frame_dir && b->window) {
        char path[2048];
        snprintf(path, sizeof(path), "%s/browser-%04d.png", h->frame_dir,
                 h->frame_index);
        dc_write_png(b->window, path);
    }
    if (!h->shot) return;
    bool want = false;
    if (h->shot_frame > 0 && h->frame_index == h->shot_frame)
        want = true;
    else if (h->shot_frame <= 0 && h->limit > 0 &&
             h->frame_index == h->limit)
        want = true;
    if (want && b->window) {
        bool ok = dc_write_png(b->window, h->shot);
        if (getenv("DUNE_BROWSER_DEBUG"))
            fprintf(stderr, "[browser] save shot=%s frame=%d ok=%d\n", h->shot,
                    h->frame_index, ok ? 1 : 0);
        if (ok) h->shot_written = true;
    }
}

static void be_present(Browser *b, DuneCanvas *window) {
    (void)window;
    BeHeadless *h = (BeHeadless *)b->backend->ctx;
    save_frame(h, b);
    h->frame_index++;
    if (!b->headless) usleep(16000);
}

static void be_open_url(Browser *b, const char *url) {
    (void)b;
    if (url) fprintf(stderr, "[browser] open url: %s\n", url);
}

static void be_shutdown(Browser *b) {
    if (!b || !b->backend) return;
    BeHeadless *h = (BeHeadless *)b->backend->ctx;
    if (!h) return;
    free(h->events);
    free(h->shot);
    free(h->frame_dir);
    free(h);
    b->backend = NULL;
}

BrowserBackend *browser_backend_headless(Browser *b, int frames,
                                         const char *events,
                                         const char *shot_path,
                                         int shot_frame,
                                         const char *frame_dir) {
    BeHeadless *h = (BeHeadless *)calloc(1, sizeof(*h));
    if (!h) return NULL;
    h->b = b;
    h->limit = frames > 0 ? frames : 120;
    h->frame_index = 1;
    h->shot_frame = shot_frame;
    if (shot_path && *shot_path) h->shot = strdup(shot_path);
    if (frame_dir && *frame_dir) h->frame_dir = strdup(frame_dir);
    parse_events(h, events);
    h->backend.ctx = h;
    h->backend.pump = be_pump;
    h->backend.present = be_present;
    h->backend.open_url = be_open_url;
    h->backend.shutdown = be_shutdown;
    h->backend.headless = true;
    b->headless = true;
    return &h->backend;
}

void browser_headless_finish(Browser *b) {
    if (!b || !b->backend) return;
    BeHeadless *h = (BeHeadless *)b->backend->ctx;
    if (h->shot && !h->shot_written && b->window) {
        bool ok = dc_write_png(b->window, h->shot);
        if (getenv("DUNE_BROWSER_DEBUG"))
            fprintf(stderr, "[browser] finish shot=%s ok=%d\n", h->shot,
                    ok ? 1 : 0);
        if (ok) h->shot_written = true;
    }
}
