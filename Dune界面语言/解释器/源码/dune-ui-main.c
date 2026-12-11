/*
 * dune-ui —— 界面语言的无头运行器
 *
 * 用法：
 *   dune-ui 示例/01-计数器.dui --frames 120 --shot 截图/计数器.png
 *   dune-ui 示例/02-调色板.dui --events "30:click=120,200;31:up=120,200"
 *   dune-ui --size 1280x800 --scale 2 --frames 60 app.dui
 */
#include "dune-embed.h"
#include "dune-headless.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void usage(void) {
    printf(
        "dune-ui 1.1 — Dune 界面语言（自绘，无 HTML/CSS/JS）\n"
        "\n"
        "用法：\n"
        "  dune-ui <页面.dui> [选项]\n"
        "\n"
        "选项：\n"
        "  --size 1280x800     画布逻辑尺寸（默认 1280x800）\n"
        "  --scale 1|2         像素倍率（默认 1；2 适合 Retina 截图）\n"
        "  --frames N          最多渲染 N 帧（默认 120）\n"
        "  --shot 文件.png     在最后一帧写 PNG\n"
        "  --shot-frame N      指定截图帧（默认最后一帧）\n"
        "  --frame-dir 目录    逐帧写出 PNG\n"
        "  --events 脚本       注入输入，格式：帧:动作=参数;...\n"
        "                      动作：move/down/up/click/wheel/key/quit/\n"
        "                            resize/nav\n"
        "  --font 文件.ttf     指定字体（默认系统 Arial Unicode）\n"
        "  --quiet             不打印运行摘要\n"
        "  --version           显示版本\n");
}

static void dirname_of(const char *path, char *out, size_t cap) {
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

static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

int main(int argc, char **argv) {
    const char *page = NULL;
    const char *shot = NULL;
    const char *events = NULL;
    const char *frame_dir = NULL;
    const char *font = NULL;
    int width = 1280, height = 800;
    float scale = 1.0f;
    int frames = 120;
    int shot_frame = 0;
    bool quiet = false;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            usage();
            return 0;
        } else if (strcmp(a, "--version") == 0) {
            printf("dune-ui 1.1\n");
            return 0;
        } else if (strcmp(a, "--size") == 0 && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &width, &height) != 2) {
                fprintf(stderr, "dune-ui：无法解析尺寸“%s”\n", argv[i]);
                return 2;
            }
        } else if (strcmp(a, "--scale") == 0 && i + 1 < argc) {
            scale = (float)atof(argv[++i]);
        } else if (strcmp(a, "--frames") == 0 && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if (strcmp(a, "--shot") == 0 && i + 1 < argc) {
            shot = argv[++i];
        } else if (strcmp(a, "--shot-frame") == 0 && i + 1 < argc) {
            shot_frame = atoi(argv[++i]);
        } else if (strcmp(a, "--frame-dir") == 0 && i + 1 < argc) {
            frame_dir = argv[++i];
        } else if (strcmp(a, "--events") == 0 && i + 1 < argc) {
            events = argv[++i];
        } else if (strcmp(a, "--font") == 0 && i + 1 < argc) {
            font = argv[++i];
        } else if (strcmp(a, "--quiet") == 0) {
            quiet = true;
        } else if (a[0] == '-') {
            fprintf(stderr, "dune-ui：未知选项“%s”\n", a);
            return 2;
        } else if (!page) {
            page = a;
        } else {
            fprintf(stderr, "dune-ui：多余的参数“%s”\n", a);
            return 2;
        }
    }
    if (!page) {
        usage();
        return 2;
    }
    if (frames <= 0) frames = 120;
    if (width < 64) width = 64;
    if (height < 64) height = 64;

    char base[PATH_MAX];
    dirname_of(page, base, sizeof(base));

    char fontpath[1024] = "";
    if (!dc_font_init(font, NULL)) {
        fprintf(stderr, "dune-ui：找不到可用的 TrueType 字体；可用 --font "
                        "指定路径，或设置 DUNE_FONT。\n");
        return 2;
    }

    snprintf(fontpath, sizeof(fontpath), "%s", dc_font_path());
    DuneHeadless *headless =
        dui_headless_new(width, height, scale, frames, events, shot,
                         shot_frame, frame_dir);
    if (!headless) {
        fprintf(stderr, "dune-ui：内存不足\n");
        return 2;
    }
    DuneBackend *backend = dui_headless_backend(headless);
    dui_init(backend);
    dui_set_base_dir(base);

    double t0 = now_seconds();
    char *error = NULL;
    int code = dune_embed_file(page, base, &error);
    dui_headless_finish(headless);
    double t1 = now_seconds();
    int rendered = dui_headless_frames(headless);
    bool shot_ok = dui_headless_shot_written(headless);
    const char *note = dui_headless_last_error(headless);
    dui_shutdown();
    dui_headless_free(headless);

    if (!quiet) {
        printf("页面：%s\n", page);
        printf("字体：%s\n", fontpath);
        printf("画布：%dx%d · 倍率 %.2g · 帧数 %d · 用时 %.0f ms\n", width,
               height, scale, rendered, (t1 - t0) * 1000.0);
        if (shot)
            printf("截图：%s（%s）\n", shot, shot_ok ? "已写出" : "未写出");
        if (note && *note) printf("提示：%s\n", note);
    }
    if (code != 0) {
        fprintf(stderr, "Dune 界面错误：%s\n", error ? error : "未知错误");
        free(error);
        return 1;
    }
    free(error);
    return shot && !shot_ok ? 1 : 0;
}
