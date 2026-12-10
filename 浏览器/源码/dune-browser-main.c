/*
 * dune-browse —— Dune 自绘浏览器
 *
 * 无头：dune-browse --headless --page 01-计数器.dui --frames 90 \
 *                       --shot 截图/浏览器-计数器.png
 * 窗口：dune-browse
 */
#include "dune-browser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *kPageFiles[] = {
    "00-首页.dui",  "01-计数器.dui", "02-调色板.dui", "03-数据图.dui",
    "04-多语言.dui", "05-沙丘.dui",   "06-关于.dui",   "07-English.dui",
};

static void usage(void) {
    printf(
        "dune-browse 1.1 — Dune 自绘界面浏览器\n"
        "\n"
        "用法：\n"
        "  dune-browse                       打开窗口，进入首页\n"
        "  dune-browse --page 01-计数器.dui  打开指定页面\n"
        "  dune-browse --headless ...        无头渲染并写 PNG\n"
        "\n"
        "选项：\n"
        "  --headless          不创建窗口，直接渲染\n"
        "  --no-sidebar        启动时不显示左侧页面列表\n"
        "  --immersive         无边框沉浸模式：隐藏侧栏/状态栏，页面铺满内容区\n"
        "  --page 文件         起始页面（相对页面目录）\n"
        "  --root 目录         页面目录（默认自动查找 界面/示例）\n"
        "  --size 宽x高        窗口逻辑尺寸（默认 1360x860）\n"
        "  --scale 倍率        像素倍率（默认 1；Retina 窗口自动 2）\n"
        "  --frames N          无头模式最多渲染 N 帧（默认 120）\n"
        "  --shot 文件.png     无头模式在最后一帧写 PNG\n"
        "  --shot-frame N      指定截图帧\n"
        "  --frame-dir 目录    逐帧写出 PNG\n"
        "  --events 脚本       无头输入：帧:动作=参数;...\n"
        "                      动作：move/down/up/click/wheel/key/quit/\n"
        "                            resize\n"
        "  --font 文件.ttf     指定字体\n"
        "  --manifest 文件     页面清单（文件|中文名|英文名|副标题|英文副标题|图标）\n"
        "  --list              列出页面\n"
        "  --version           显示版本\n");
}

int main(int argc, char **argv) {
    bool headless = false;
    bool no_sidebar = false;
    bool immersive = false;
    bool size_set = false;
    const char *page = NULL;
    const char *root = NULL;
    const char *shot = NULL;
    const char *events = NULL;
    const char *frame_dir = NULL;
    const char *font = NULL;
    const char *manifest = NULL;
    int width = 1360, height = 860;
    float scale = 0; /* 0 = 自动 */
    int frames = 120;
    int shot_frame = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            usage();
            return 0;
        } else if (strcmp(a, "--version") == 0) {
            printf("dune-browse 1.1\n");
            return 0;
        } else if (strcmp(a, "--headless") == 0) {
            headless = true;
        } else if (strcmp(a, "--no-sidebar") == 0) {
            no_sidebar = true;
        } else if (strcmp(a, "--immersive") == 0) {
            immersive = true;
        } else if (strcmp(a, "--page") == 0 && i + 1 < argc) {
            page = argv[++i];
        } else if (strcmp(a, "--root") == 0 && i + 1 < argc) {
            root = argv[++i];
        } else if (strcmp(a, "--size") == 0 && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &width, &height) != 2) {
                fprintf(stderr, "dune-browse：无法解析尺寸\n");
                return 2;
            }
            size_set = true;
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
        } else if (strcmp(a, "--manifest") == 0 && i + 1 < argc) {
            manifest = argv[++i];
        } else if (strcmp(a, "--list") == 0) {
            for (size_t k = 0; k < sizeof(kPageFiles) / sizeof(kPageFiles[0]);
                 k++)
                printf("%s\n", kPageFiles[k]);
            return 0;
        } else if (a[0] == '-') {
            fprintf(stderr, "dune-browse：未知选项“%s”\n", a);
            return 2;
        } else if (!page) {
            page = a;
        } else {
            fprintf(stderr, "dune-browse：多余的参数“%s”\n", a);
            return 2;
        }
    }
    if (shot && !headless) headless = true;
    if (immersive) {
        no_sidebar = true;
        if (!size_set) {
            width = 1200;
            height = 826;
        }
    }
    if (!dc_font_init(font, NULL)) {
        fprintf(stderr, "dune-browse：找不到 TrueType 字体，可用 --font 指定。\n");
        return 2;
    }
    if (scale <= 0) scale = 1.0f;
    if (width < 960) width = 960;
    if (height < 640) height = 640;

    Browser *b = browser_new(width, height, scale);
    if (!b) {
        fprintf(stderr, "dune-browse：无法创建浏览器\n");
        return 2;
    }
    BrowserBackend *backend = NULL;
#ifdef DUNE_COCOA
    if (!headless) backend = browser_backend_cocoa(b);
#endif
    if (!backend) {
        if (!headless)
            fprintf(stderr,
                    "dune-browse：窗口后端不可用，改用无头渲染。\n");
        headless = true;
        backend = browser_backend_headless(b, frames, events, shot,
                                           shot_frame, frame_dir);
    }
    if (!backend) {
        fprintf(stderr, "dune-browse：无法创建后端\n");
        browser_free(b);
        return 2;
    }
    if (manifest && *manifest)
        snprintf(b->manifest, sizeof(b->manifest), "%s", manifest);
    if (no_sidebar) {
        b->sidebar_open = false;
        b->chrome_dirty = true;
    }
    b->immersive = immersive;
    b->backend = backend;
    b->headless = headless;
    int code = browser_run(b, root, page);
    if (headless) browser_headless_finish(b);
    browser_free(b);
    dc_font_shutdown();
    return code;
}
